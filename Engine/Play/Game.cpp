// SPDX-License-Identifier: MIT
// Play/Game.cpp — 게임 폴더를 읽고 고정 스텝으로 굴린다. 설계는 Game.h 머리말.
#include "Play/Game.h"

#include "Asset/Gltf.h"

#include "Doc/Document.h"
#include "Foundation/FileSystem.h"
#include "Foundation/Log.h"
#include "Foundation/StringUtil.h"
#include "Play/Eval.h"
#include "Schema/Registry.h"
#include "Schema/Validator.h"
#include "Verbs/SemanticCheck.h"
#include "Verbs/Verb.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

namespace alice::play {
namespace {

using verbs::Expr;
using verbs::ExprKind;
using verbs::ExprPtr;
using math::Mat4;
using math::Vec3;
using math::Vec4;

// ── 컴파일된 콘텐츠 ────────────────────────────────────────────────────────
struct CompiledExpr {
    ExprPtr     expr;
    std::string text;
    std::string file;
    Mark        mark;
};

struct CompiledAction {
    std::string  verb;
    Value        args;
    CompiledExpr expr;      ///< var.compute 의 식
    std::string  file;
    Mark         mark;
};

struct CompiledRule {
    CompiledExpr                when;
    std::vector<CompiledAction> actions;
    bool  once = false;
    bool  spent = false;
    f64   cooldown = 0;
    f64   lastFired = -1e18;
};

struct DeriveEntry {
    std::string  name;
    CompiledExpr expr;
};

/// "주문 {order + 1}/4" 같은 템플릿. 조각마다 글자 또는 식(+형식).
struct TextPart {
    std::string  literal;
    CompiledExpr expr;
    std::string  format;   ///< "" | ".2f" | "d" ...
};

struct Bind {
    CompiledExpr position[3], rotation[3], scale[3], target[3];
    CompiledExpr visible, color;
};

struct ActorRt {
    std::string name;
    Vec3 position{0, 0, 0}, rotation{0, 0, 0}, scale{1, 1, 1};
    bool active = true;
    // primitive
    std::string shape;
    Vec4 color{1, 1, 1, 1};
    // mesh
    std::string meshAsset;     ///< 해석된 파일 경로(못 찾았으면 빈 문자열)
    std::string meshName;      ///< 문서에 적힌 이름
    std::string meshFallback;  ///< 모델을 찾으면 숨길 자식 이름
    std::string meshFile;      ///< 진단 위치
    Mark meshMark;
    bool hiddenByAsset = false;
    // text
    bool hasText = false;
    std::vector<TextPart> text;
    std::string anchor = "topLeft";
    float offsetX = 0, offsetY = 0, textSize = 40;
    int align = -1;
    // camera / light
    bool hasCamera = false;
    float fov = 60, nearZ = 0.1f, farZ = 500;
    i64 priority = 0;
    Vec4 clear{0.1f, 0.11f, 0.14f, 1};
    bool hasTarget = false;
    Vec3 target{0, 0, 0};
    bool hasLight = false;
    std::string lightType;
    Vec4 lightColor{1, 1, 1, 1};
    f64 lightIntensity = 1;

    Bind bind;
    usize parent = static_cast<usize>(-1);
    // repeat: 표의 몇째 행으로 펼쳐진 액터인지(자식도 물려받는다). -1 이면 펼친 것이 아니다.
    i64 row = -1;
    std::string repeatTable;
};

/// 식이 부르는 함수 이름을 모은다. CollectNames 는 호출 대상 이름을 건너뛰므로 따로 본다.
void CollectCalls(const Expr& e, std::set<std::string>& out) {
    if (e.kind == ExprKind::Call && !e.children.empty() && e.children[0]) {
        const std::string q = e.children[0]->QualifiedName();
        if (!q.empty()) out.insert(q);
    }
    for (const ExprPtr& c : e.children)
        if (c) CollectCalls(*c, out);
}

Vec3 ReadVec3(const Value* v, Vec3 fallback) {
    if (!v || !v->IsSeq() || v->Size() != 3) return fallback;
    return {static_cast<float>(v->At(0).AsFloat()), static_cast<float>(v->At(1).AsFloat()),
            static_cast<float>(v->At(2).AsFloat())};
}

Vec4 ReadColor(const Value* v, Vec4 fallback) {
    if (!v || !v->IsString()) return fallback;
    return math::ParseColor(v->AsString().c_str(), fallback);
}

void CollectNames(const Expr& e, std::set<std::string>& out) {
    if (e.kind == ExprKind::Identifier || e.kind == ExprKind::Member) {
        const std::string q = e.QualifiedName();
        if (!q.empty()) out.insert(q);
        if (e.kind == ExprKind::Member) return;
    }
    if (e.kind == ExprKind::Call) {
        for (usize i = 1; i < e.children.size(); ++i)
            if (e.children[i]) CollectNames(*e.children[i], out);
        return;
    }
    for (const ExprPtr& c : e.children)
        if (c) CollectNames(*c, out);
}

std::string FormatNumber(f64 n, std::string_view fmt) {
    char buf[64];
    if (fmt == "d") {
        std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(std::floor(n)));
        return buf;
    }
    if (fmt.size() >= 3 && fmt[0] == '.' && fmt.back() == 'f') {
        const int digits = std::clamp(std::atoi(std::string(fmt.substr(1, fmt.size() - 2)).c_str()), 0, 9);
        std::snprintf(buf, sizeof buf, "%.*f", digits, n);
        return buf;
    }
    return ToDisplay(Value{n});
}

} // namespace

// ── Impl ───────────────────────────────────────────────────────────────────
struct Game::Impl {
    std::string dir;
    std::string contentRoot;
    u32 localAssetCount = 0;   ///< LocalAssets.yaml 로 해석된(개인) 모델 수
    std::string name;
    f64 dt = 1.0 / 60.0;
    u64 tick = 0;
    math::Vec2i window{1600, 900};

    std::vector<InputActionInfo> inputs;
    std::set<std::string> held, prevHeld;
    bool focused = true;

    std::map<std::string, Value, std::less<>> vars;          ///< 전역 상태(모든 behavior 의 variables)
    std::map<std::string, Value, std::less<>> derived;       ///< 이번 틱의 derive 결과
    std::map<std::string, Value, std::less<>> tables;        ///< 이름 → 행(맵)의 목록
    std::vector<DeriveEntry> derive;            ///< 의존 순서로 정렬됨
    std::vector<CompiledRule> rules;
    std::vector<ActorRt> actors;
    std::vector<SoundRequest> sounds;
    std::vector<std::string> knownSounds;

    DiagnosticBag runtimeDiags;
    std::set<std::string> reported;

    // ── 평가 환경 ──
    class Env : public IEvalEnv {
    public:
        /// actor 가 repeat 로 펼친 액터(또는 그 자식)면 repeat.index / repeat.get 을 읽을 수 있다.
        explicit Env(const Impl& g, const ActorRt* actor = nullptr) : m_g(g), m_actor(actor) {}
        bool Read(std::string_view n, Value& out) const override {
            if (auto it = m_g.derived.find(n); it != m_g.derived.end()) { out = it->second; return true; }
            if (auto it = m_g.vars.find(n); it != m_g.vars.end()) { out = it->second; return true; }
            if (n == "time.delta") { out = Value{m_g.dt}; return true; }
            if (n == "time.now")   { out = Value{static_cast<f64>(m_g.tick) * m_g.dt}; return true; }
            if (n == "time.frame") { out = Value{static_cast<f64>(m_g.tick)}; return true; }
            if (n == "app.focused") { out = Value{m_g.focused}; return true; }
            if (n == "repeat.index" && m_actor && m_actor->row >= 0) {
                out = Value{static_cast<f64>(m_actor->row)};
                return true;
            }
            return false;
        }
        bool Call(std::string_view n, std::span<const Value> a, Value& out,
                  std::string& error) const override {
            if (n == "repeat.get") {
                if (!m_actor || m_actor->row < 0) {
                    error = "repeat.get 은 repeat 로 펼친 액터(와 그 자식)의 식에서만 부를 수 있다";
                    return false;
                }
                if (a.size() != 1 || !a[0].IsString()) {
                    error = "열 이름 문자열 하나를 받는다. 예) repeat.get(\"ms\")";
                    return false;
                }
                const Value args[3] = {Value{m_actor->repeatTable}, Value{static_cast<f64>(m_actor->row)}, a[0]};
                return Call("table.get", args, out, error);
            }
            auto actionArg = [&](std::string& act) {
                if (a.size() != 1 || !a[0].IsString()) {
                    error = "행동 이름 문자열 하나를 받는다. 예) input.held(\"Drive\")";
                    return false;
                }
                act = a[0].AsString();
                return true;
            };
            std::string act;
            if (n == "input.held") {
                if (!actionArg(act)) return false;
                out = Value{m_g.held.count(act) > 0};
                return true;
            }
            if (n == "input.pressed") {
                if (!actionArg(act)) return false;
                out = Value{m_g.held.count(act) > 0 && m_g.prevHeld.count(act) == 0};
                return true;
            }
            if (n == "input.released") {
                if (!actionArg(act)) return false;
                out = Value{m_g.held.count(act) == 0 && m_g.prevHeld.count(act) > 0};
                return true;
            }
            if (n == "input.axis") {
                if (!actionArg(act)) return false;
                out = Value{m_g.held.count(act + "+") ? 1.0 : (m_g.held.count(act + "-") ? -1.0 : 0.0)};
                return true;
            }
            if (n == "table.count") {
                if (a.size() != 1 || !a[0].IsString()) { error = "표 이름 하나를 받는다"; return false; }
                auto it = m_g.tables.find(a[0].AsString());
                if (it == m_g.tables.end()) { error = Fmt("'{}' 표가 없다", a[0].AsString()); return false; }
                out = Value{static_cast<f64>(it->second.Size())};
                return true;
            }
            if (n == "table.get") {
                if (a.size() != 3 || !a[0].IsString() || !a[1].IsNumber() || !a[2].IsString()) {
                    error = "table.get(\"표\", 행번호(0부터), \"열\") 형태로 부른다";
                    return false;
                }
                auto it = m_g.tables.find(a[0].AsString());
                if (it == m_g.tables.end()) { error = Fmt("'{}' 표가 없다", a[0].AsString()); return false; }
                const i64 row = static_cast<i64>(std::floor(a[1].AsFloat()));
                if (row < 0 || static_cast<usize>(row) >= it->second.Size()) {
                    error = Fmt("'{}' 표에는 {}행이 없다 (행 수 {})", a[0].AsString(), row,
                                static_cast<u64>(it->second.Size()));
                    return false;
                }
                const Value* cell = it->second.At(static_cast<usize>(row)).Find(a[2].AsString());
                if (!cell) { error = Fmt("'{}' 표에 '{}' 열이 없다", a[0].AsString(), a[2].AsString()); return false; }
                out = cell->IsNumber() ? Value{cell->AsFloat()} : *cell;
                return true;
            }
            return false;
        }
    private:
        const Impl& m_g;
        const ActorRt* m_actor;
    };

    void Report(const CompiledExpr& ce, const Diagnostic& d) {
        const std::string key = ce.file + ":" + ce.text;
        if (!reported.insert(key).second) return;
        Diagnostic copy = d;
        copy.file = ce.file;
        if (copy.mark.line == 0) copy.mark = ce.mark;
        runtimeDiags.Add(std::move(copy));
        ALICE_LOG_ERROR("play", "play.eval.failed").Msg(d.message).F("file", ce.file).F("expr", ce.text);
    }

    bool Eval(const CompiledExpr& ce, Value& out, const ActorRt* actor = nullptr) {
        if (!ce.expr) return false;
        Env env(*this, actor);
        Result<Value> r = Evaluate(*ce.expr, env);
        if (!r) { Report(ce, r.Error()); return false; }
        out = std::move(r.Value());
        return true;
    }

    f64 EvalNumber(const CompiledExpr& ce, f64 fallback, const ActorRt* actor = nullptr) {
        Value v;
        if (!Eval(ce, v, actor)) return fallback;
        return v.IsNumber() ? v.AsFloat() : (Truthy(v) ? 1.0 : 0.0);
    }

    // ── 한 틱 ──
    void ComputeDerived() {
        derived.clear();
        for (const DeriveEntry& d : derive) {
            Value v;
            if (!Eval(d.expr, v)) v = Value{0.0};
            derived[d.name] = std::move(v);
        }
    }

    struct Pending {
        const CompiledAction* action;
        Value computed;    ///< var.compute 결과
    };

    void Step(const std::set<std::string>& nowHeld) {
        prevHeld = held;
        held = nowHeld;
        ComputeDerived();

        const f64 now = static_cast<f64>(tick) * dt;
        std::vector<Pending> pending;
        for (CompiledRule& r : rules) {
            if (r.once && r.spent) continue;
            if (r.cooldown > 0 && now - r.lastFired < r.cooldown) continue;
            Value w;
            if (!Eval(r.when, w) || !Truthy(w)) continue;
            r.spent = true;
            r.lastFired = now;
            for (const CompiledAction& a : r.actions) {
                Pending p{&a, {}};
                if (a.verb == "var.compute" && !Eval(a.expr, p.computed)) continue;
                pending.push_back(std::move(p));
            }
        }
        for (Pending& p : pending) Apply(*p.action, p.computed);
        ++tick;
        // 다음 프레임 그리기와 질의가 바뀐 상태를 보도록 derive 를 다시 계산한다.
        ComputeDerived();
    }

    void Apply(const CompiledAction& a, Value& computed) {
        const Value& args = a.args;
        if (a.verb == "var.compute") {
            vars[args["name"].AsString()] = std::move(computed);
        } else if (a.verb == "var.set") {
            const Value& v = args["value"];
            vars[args["name"].AsString()] = v.IsNumber() ? Value{v.AsFloat()} : v;
        } else if (a.verb == "var.add") {
            Value& slot = vars[args["name"].AsString()];
            f64 n = slot.AsFloat() + args["amount"].AsFloat();
            if (const Value* lo = args.Find("min")) n = std::max(n, lo->AsFloat());
            if (const Value* hi = args.Find("max")) n = std::min(n, hi->AsFloat());
            slot = Value{n};
        } else if (a.verb == "audio.play") {
            SoundRequest s;
            s.sound = args["sound"].AsString();
            if (const Value* vol = args.Find("volume")) s.volume = vol->AsFloat();
            sounds.push_back(std::move(s));
        } else if (a.verb == "log.write") {
            ALICE_LOG_INFO("gameplay", args["event"].AsString().c_str())
                .Msg(args.Has("message") ? args["message"].AsString() : std::string{})
                .F("tick", static_cast<i64>(tick));
        }
    }

    Vec3 EvalVec3(const CompiledExpr (&e)[3], Vec3 base, const ActorRt* actor = nullptr) {
        f64 c[3] = {base.x, base.y, base.z};
        for (int i = 0; i < 3; ++i)
            if (e[i].expr) c[i] = EvalNumber(e[i], c[i], actor);
        return {static_cast<float>(c[0]), static_cast<float>(c[1]), static_cast<float>(c[2])};
    }

    std::string RenderText(const std::vector<TextPart>& parts, const ActorRt* actor = nullptr) {
        std::string out;
        for (const TextPart& p : parts) {
            if (!p.expr.expr) { out += p.literal; continue; }
            Value v;
            if (!Eval(p.expr, v, actor)) { out += "?"; continue; }
            out += (v.IsNumber() && !p.format.empty()) ? FormatNumber(v.AsFloat(), p.format)
                                                        : ToDisplay(v);
        }
        return out;
    }
};

// ── 로딩 ───────────────────────────────────────────────────────────────────
namespace {

class Loader {
public:
    Loader(Game::Impl& g, DiagnosticBag& d) : m_g(g), m_diags(d) {}

    bool Run(const std::string& projectDir) {
        m_g.dir = fs::Normalize(projectDir);
        doc::Document project;
        if (!LoadChecked(fs::Join(m_g.dir, "project.yaml"), "alice/project/1", project)) return false;
        m_g.name = project.root["name"].AsString();
        m_contentRoot = fs::Join(m_g.dir, project.root.Has("contentRoot")
                                              ? project.root["contentRoot"].AsString()
                                              : std::string("."));
        m_g.contentRoot = m_contentRoot;
        if (const Value* sim = project.root.Find("simulation")) {
            if (const Value* rate = sim->Find("tickRate")) m_g.dt = 1.0 / std::max(1.0, rate->AsFloat());
        }
        if (const Value* r = project.root.Find("renderer")) {
            if (const Value* res = r->Find("resolution"); res && res->IsSeq() && res->Size() == 2) {
                m_g.window = {static_cast<int>(res->At(0).AsInt()), static_cast<int>(res->At(1).AsInt())};
            }
        }

        // 입력 맵: 콘텐츠 루트 아래 *.input.yaml 전부.
        for (const std::string& f : fs::ListFiles(m_contentRoot, ".yaml", true)) {
            if (f.ends_with(".input.yaml")) LoadInput(f);
        }

        doc::Document scene;
        const std::string scenePath = fs::Join(m_contentRoot, project.root["startScene"].AsString());
        if (!LoadChecked(scenePath, "alice/scene/1", scene)) return false;
        if (const Value* actors = scene.root.Find("actors")) {
            // behavior(표 포함)를 먼저 전부 읽는다. repeat 는 액터를 읽는 순간 표의 행 수를 알아야 한다.
            // 읽는 순서는 LoadActor 와 같은 전위 순회라 규칙 순서는 그대로다.
            PreloadBehaviors(*actors);
            for (usize i = 0; i < actors->Size(); ++i) LoadActor(actors->At(i), scenePath, static_cast<usize>(-1));
        }
        ApplyFallbacks();
        // 변수는 전역이다. 어느 behavior 가 먼저 읽혔는지에 판정이 달라지지 않게, 이름 검사는 전부 읽은 뒤에 한다.
        CheckDeriveShadows();
        for (const CompiledRule& r : m_g.rules)
            for (const CompiledAction& a : r.actions) CheckRuntimeVerb(a);
        CheckNames();
        SortDerive();
        return !m_diags.HasErrors();
    }

private:
    bool LoadChecked(const std::string& path, std::string_view expectSchema, doc::Document& out) {
        DiagnosticBag local;
        if (!doc::LoadDocument(path, out, local)) {
            if (!fs::Exists(path)) {
                Diagnostic& d = m_diags.Error("play.file.missing", Fmt("'{}' 파일이 없다", path));
                d.file = path;
                d.hint = "project.yaml 의 startScene 이나 actor 의 behaviors 경로를 게임 폴더 기준으로 적었는지 확인하라";
            }
            for (const Diagnostic& d : local.Items()) m_diags.Add(d);
            return false;
        }
        const std::string id = out.SchemaId();
        if (id != expectSchema) {
            Diagnostic& d = m_diags.Error("play.schema.mismatch",
                                          Fmt("'{}' 는 {} 문서여야 하는데 '{}' 이다", path, expectSchema, id));
            d.file = path;
            d.mark = out.root["schema"].mark;
            d.hint = Fmt("첫 줄을 'schema: {}' 로 하거나 경로를 바로잡아라", expectSchema);
            return false;
        }
        const schema::Registry& reg = schema::Registry::Global();
        if (schema::SchemaPtr s = reg.Find(id)) schema::Validate(out.root, *s, reg, local);
        if (!local.HasErrors()) {
            verbs::CheckDocumentSemantics(out.root, verbs::VerbRegistry::Global(), reg, local, path);
        }
        local.SetFileIfEmpty(path);
        local.AttachSnippets(out.text);
        const bool ok = !local.HasErrors();
        for (const Diagnostic& d : local.Items()) m_diags.Add(d);
        return ok;
    }

    CompiledExpr Compile(const Value& v, const std::string& file) {
        CompiledExpr ce;
        ce.file = file;
        ce.mark = v.mark;
        ce.text = v.IsString() ? v.AsString() : v.ToScalarText();
        // repeat 로 펼친 액터는 같은 자리의 식을 행 수만큼 다시 읽는다. 한 번만 파싱하고(진단도 한 번),
        // AST 는 공유한다 — 평가는 부작용이 없다.
        const std::string key = Fmt("{}:{}:{}:{}", file, v.mark.line, v.mark.column, ce.text);
        if (auto it = m_compiled.find(key); it != m_compiled.end()) return it->second;
        ce = CompileUncached(ce, v.mark);
        m_compiled.emplace(key, ce);
        return ce;
    }

    CompiledExpr CompileUncached(CompiledExpr ce, const Mark& mark) {
        const std::string& file = ce.file;
        DiagnosticBag local;
        if (!verbs::ParseExpression(ce.text, ce.expr, local, mark)) {
            for (Diagnostic d : local.Items()) {
                if (d.file.empty()) d.file = file;
                m_diags.Add(d);
            }
            ce.expr.reset();
        }
        return ce;
    }

    void LoadInput(const std::string& path) {
        doc::Document d;
        if (!LoadChecked(path, "alice/input/1", d)) return;
        const Value& acts = d.root["actions"];
        for (usize i = 0; i < acts.Size(); ++i) {
            InputActionInfo info;
            info.name = acts.At(i)["name"].AsString();
            info.type = acts.At(i)["type"].AsString();
            const Value& b = acts.At(i)["bindings"];
            for (usize j = 0; j < b.Size(); ++j) info.bindings.push_back(b.At(j).AsString());
            m_g.inputs.push_back(std::move(info));
        }
    }

    void PreloadBehaviors(const Value& actors) {
        for (usize i = 0; i < actors.Size(); ++i) {
            const Value& a = actors.At(i);
            if (const Value* bs = a.Find("behaviors")) {
                for (usize j = 0; j < bs->Size(); ++j) LoadBehavior(fs::Join(m_contentRoot, bs->At(j).AsString()));
            }
            if (const Value* ch = a.Find("children")) PreloadBehaviors(*ch);
        }
    }

    /// repeat: "표" 가 있으면 그 표의 행마다 이 액터(와 자식)를 하나씩 펼친다. 식에서 repeat.index 로
    /// 몇째 행인지, repeat.get("열") 로 그 행의 값을 읽는다. 행 수는 불러올 때 정해진다(표는 고정 데이터).
    void LoadActor(const Value& a, const std::string& file, usize parent, i64 row = -1,
                   const std::string& repeatTable = {}) {
        const Value* rep = a.Find("repeat");
        if (!rep) {
            LoadActorOne(a, file, parent, row, repeatTable, a["name"].AsString());
            return;
        }
        const std::string table = rep->AsString();
        if (row >= 0) {
            if (row > 0) return;   // 바깥 행마다 같은 실수를 되풀이해 알리지 않는다
            Diagnostic& d = m_diags.Error("play.repeat.nested",
                                          Fmt("'{}' 는 이미 '{}' 로 펼친 액터 안에서 다시 repeat 한다",
                                              a["name"].AsString(), repeatTable));
            d.file = file;
            d.mark = rep->mark;
            d.hint = "repeat.index 가 어느 표의 행인지 모호해진다. 바깥 repeat 하나만 두고, "
                     "안쪽은 repeat.get 으로 같은 행의 다른 열을 읽어라";
            return;
        }
        auto it = m_g.tables.find(table);
        if (it == m_g.tables.end() || !it->second.IsSeq()) {
            Diagnostic& d = m_diags.Error("play.repeat.unknown_table",
                                          Fmt("'{}' 의 repeat 표 '{}' 가 behavior tables 에 없다",
                                              a["name"].AsString(), table));
            d.file = file;
            d.mark = rep->mark;
            std::vector<std::string> names;
            for (const auto& [k, _] : m_g.tables) names.push_back(k);
            const std::string close = ClosestMatch(table, names);
            d.hint = close.empty() ? "씬의 behavior 문서 tables 에 '이름: [행, ...]' 으로 표를 선언하라"
                                   : Fmt("'{}' 을(를) 뜻했는가?", close);
            return;
        }
        for (usize r = 0; r < it->second.Size(); ++r) {
            LoadActorOne(a, file, parent, static_cast<i64>(r), table,
                         Fmt("{}[{}]", a["name"].AsString(), static_cast<u64>(r)));
        }
    }

    void LoadActorOne(const Value& a, const std::string& file, usize parent, i64 row,
                      const std::string& repeatTable, std::string name) {
        ActorRt rt;
        rt.name = std::move(name);
        rt.parent = parent;
        rt.row = row;
        rt.repeatTable = repeatTable;
        rt.active = a.Has("active") ? a["active"].AsBool(true) : true;
        if (const Value* t = a.Find("transform")) {
            rt.position = ReadVec3(t->Find("position"), rt.position);
            rt.rotation = ReadVec3(t->Find("rotation"), rt.rotation);
            rt.scale = ReadVec3(t->Find("scale"), rt.scale);
        }
        if (const Value* c = a.Find("components")) {
            if (const Value* p = c->Find("primitive")) {
                rt.shape = (*p)["shape"].AsString();
                rt.color = ReadColor(p->Find("color"), rt.color);
            }
            if (const Value* m = c->Find("mesh")) {
                rt.meshName = (*m)["asset"].AsString();
                rt.meshFallback = (*m)["fallback"].AsString();
                rt.meshFile = file;
                rt.meshMark = (*m)["fallback"].mark;
                rt.meshAsset = ResolveAsset(rt.meshName, (*m)["asset"].mark, file, !rt.meshFallback.empty());
            }
            if (const Value* t = c->Find("text")) LoadText(*t, file, rt);
            if (const Value* cam = c->Find("camera")) {
                rt.hasCamera = true;
                rt.fov = static_cast<float>(cam->Has("fieldOfView") ? (*cam)["fieldOfView"].AsFloat() : 60.0);
                rt.nearZ = static_cast<float>(cam->Has("nearClip") ? (*cam)["nearClip"].AsFloat() : 0.1);
                rt.farZ = static_cast<float>(cam->Has("farClip") ? (*cam)["farClip"].AsFloat() : 500.0);
                rt.priority = cam->Has("priority") ? (*cam)["priority"].AsInt() : 0;
                rt.clear = ReadColor(cam->Find("clearColor"), rt.clear);
                if (const Value* tg = cam->Find("target")) { rt.hasTarget = true; rt.target = ReadVec3(tg, rt.target); }
            }
            if (const Value* l = c->Find("light")) {
                rt.hasLight = true;
                rt.lightType = (*l)["type"].AsString();
                rt.lightColor = ReadColor(l->Find("color"), rt.lightColor);
                rt.lightIntensity = l->Has("intensity") ? (*l)["intensity"].AsFloat() : 1.0;
            }
            if (const Value* b = c->Find("bind")) LoadBind(*b, file, rt.bind);
        }
        if (const Value* bs = a.Find("behaviors")) {
            for (usize i = 0; i < bs->Size(); ++i) LoadBehavior(fs::Join(m_contentRoot, bs->At(i).AsString()));
        }
        const usize index = m_g.actors.size();
        m_g.actors.push_back(std::move(rt));
        if (const Value* ch = a.Find("children")) {
            for (usize i = 0; i < ch->Size(); ++i) LoadActor(ch->At(i), file, index, row, repeatTable);
        }
    }

    void LoadBind(const Value& b, const std::string& file, Bind& out) {
        auto vec = [&](const char* key, CompiledExpr (&dst)[3]) {
            const Value* v = b.Find(key);
            if (!v) return;
            for (usize i = 0; i < 3 && i < v->Size(); ++i) {
                const Value& item = v->At(i);
                if (item.IsNull()) continue;   // null 이면 transform 값을 그대로 쓴다
                dst[i] = Compile(item, file);
            }
        };
        vec("position", out.position);
        vec("rotation", out.rotation);
        vec("scale", out.scale);
        vec("target", out.target);
        if (const Value* v = b.Find("visible")) out.visible = Compile(*v, file);
        if (const Value* v = b.Find("color")) out.color = Compile(*v, file);
    }

    void LoadText(const Value& t, const std::string& file, ActorRt& rt) {
        rt.hasText = true;
        const Value& src = t["text"];
        const std::string s = src.AsString();
        std::string lit;
        for (usize i = 0; i < s.size(); ++i) {
            if (s[i] == '{' && i + 1 < s.size() && s[i + 1] == '{') { lit += '{'; ++i; continue; }
            if (s[i] == '}' && i + 1 < s.size() && s[i + 1] == '}') { lit += '}'; ++i; continue; }
            if (s[i] != '{') { lit += s[i]; continue; }
            const usize close = s.find('}', i);
            if (close == std::string::npos) {
                Diagnostic& d = m_diags.Error("play.text.unclosed", Fmt("여는 중괄호가 닫히지 않았다: {}", s));
                d.file = file;
                d.mark = src.mark;
                d.hint = "식은 {order + 1} 처럼 중괄호로 감싼다. 글자 그대로의 중괄호는 {{ }} 로 쓴다";
                return;
            }
            if (!lit.empty()) { rt.text.push_back({lit, {}, {}}); lit.clear(); }
            std::string body = s.substr(i + 1, close - i - 1);
            TextPart part;
            if (const usize colon = body.rfind(':'); colon != std::string::npos) {
                part.format = body.substr(colon + 1);
                body = body.substr(0, colon);
            }
            Value tmp{body};
            tmp.mark = src.mark;
            part.expr = Compile(tmp, file);
            rt.text.push_back(std::move(part));
            i = close;
        }
        if (!lit.empty()) rt.text.push_back({lit, {}, {}});
        if (const Value* v = t.Find("anchor")) rt.anchor = v->AsString();
        if (const Value* v = t.Find("offset"); v && v->Size() == 2) {
            rt.offsetX = static_cast<float>(v->At(0).AsFloat());
            rt.offsetY = static_cast<float>(v->At(1).AsFloat());
        }
        if (const Value* v = t.Find("size")) rt.textSize = static_cast<float>(v->AsFloat());
        if (const Value* v = t.Find("align")) {
            const std::string& al = v->AsString();
            rt.align = al == "center" ? 0 : (al == "right" ? 1 : -1);
        }
        rt.color = ReadColor(t.Find("color"), rt.color);
    }

    void LoadBehavior(const std::string& path) {
        if (!m_loadedBehaviors.insert(path).second) return;
        doc::Document d;
        if (!LoadChecked(path, "alice/behavior/1", d)) return;
        const Value& root = d.root;
        if (const Value* vars = root.Find("variables")) {
            for (const doc::MapEntry& e : vars->Entries()) {
                if (m_g.vars.count(e.key)) {
                    Diagnostic& diag = m_diags.Error("play.var.duplicate",
                                                     Fmt("변수 '{}' 가 두 behavior 에 있다", e.key));
                    diag.file = path;
                    diag.mark = e.value.mark;
                    diag.hint = "게임 상태 변수는 씬 전체가 공유한다. 한쪽 이름을 바꿔라";
                    continue;
                }
                m_g.vars[e.key] = e.value.IsNumber() ? Value{e.value.AsFloat()} : e.value;
            }
        }
        if (const Value* tables = root.Find("tables")) {
            for (const doc::MapEntry& e : tables->Entries()) m_g.tables[e.key] = e.value;
        }
        if (const Value* der = root.Find("derive")) {
            for (const doc::MapEntry& e : der->Entries()) m_g.derive.push_back({e.key, Compile(e.value, path)});
        }
        const Value& rules = root["rules"];
        for (usize i = 0; i < rules.Size(); ++i) {
            const Value& r = rules.At(i);
            CompiledRule cr;
            cr.when = Compile(r["when"], path);
            cr.once = r.Has("once") && r["once"].AsBool();
            cr.cooldown = r.Has("cooldown") ? r["cooldown"].AsFloat() : 0.0;
            const Value& acts = r["do"];
            for (usize j = 0; j < acts.Size(); ++j) {
                const doc::MapEntry& entry = acts.At(j).Entries().front();
                CompiledAction ca;
                ca.verb = entry.key;
                ca.args = entry.value;
                ca.file = path;
                ca.mark = entry.value.mark;
                if (ca.verb == "var.compute") ca.expr = Compile(entry.value["expr"], path);
                cr.actions.push_back(std::move(ca));
            }
            m_g.rules.push_back(std::move(cr));
        }
    }

    void CheckRuntimeVerb(const CompiledAction& a) {
        static const std::set<std::string, std::less<>> kSupported = {
            "var.set", "var.add", "var.compute", "audio.play", "log.write"};
        if (!kSupported.count(a.verb)) {
            Diagnostic& d = m_diags.Warning("play.verb.unsupported",
                                            Fmt("'{}' 는 아직 실행기가 없어 무시된다", a.verb));
            d.file = a.file;
            d.mark = a.mark;
            d.hint = "지금 실행되는 동사: var.set, var.add, var.compute, audio.play, log.write. "
                     "필요하면 Engine/Play/Game.cpp 의 Apply 에 실행을 추가하라";
            return;
        }
        if (a.verb.starts_with("var.")) {
            const std::string& n = a.args["name"].AsString();
            if (!m_g.vars.count(n)) {
                Diagnostic& d = m_diags.Error("play.var.unknown", Fmt("'{}' 는 선언되지 않은 변수다", n));
                d.file = a.file;
                d.mark = a.mark;
                const std::vector<std::string> names = [&] {
                    std::vector<std::string> v;
                    for (const auto& [k, _] : m_g.vars) v.push_back(k);
                    return v;
                }();
                const std::string close = ClosestMatch(n, names);
                d.hint = close.empty() ? "behavior 의 variables 에 초깃값과 함께 선언하라"
                                       : Fmt("'{}' 을(를) 뜻했는가? 아니면 variables 에 선언하라", close);
            }
        }
    }

    /// 애셋 이름 → 파일. 개인 애셋(그 PC 의 LocalAssets.yaml) → 게임 폴더의 공개 애셋 → 없음(경고).
    /// 개인 애셋은 저장소에 없으므로, 같은 게임이 그 PC 에서는 개인 캐릭터로, 다른 곳에서는 공개 캐릭터로 돈다.
    std::string ResolveAsset(const std::string& name, const Mark& mark, const std::string& file, bool hasFallback) {
        // 찾은 파일은 머리글까지 본다. 있기만 하고 못 읽는 파일(LFS 포인터·잘린 파일)이면
        // fallback 을 숨겼다가 렌더러에서 실패해 빈자리만 남는다(리뷰에서 발견).
        auto usable = [&](const std::string& path, bool local) -> bool {
            if (!fs::Exists(path)) return false;
            if (Status s = asset::ProbeGlb(path); !s) {
                // 개인 경로는 진단 메시지에 싣지 않는다(로그·CI 출력으로 새지 않게) — 논리 이름만.
                Diagnostic& d = m_diags.Warning("play.asset.invalid",
                                                Fmt("모델 '{}' 파일을 쓸 수 없다: {}", name, s.Error().message));
                d.file = file;
                d.mark = mark;
                d.hint = local ? "Games/LocalAssets.yaml 이 가리키는 파일을 확인하라. " + s.Error().hint : s.Error().hint;
                return false;
            }
            return true;
        };
        const std::string direct = fs::Join(m_contentRoot, name);
        if (name.find('.') != std::string::npos && usable(direct, false)) return direct;
        LoadLocalAssets();
        if (auto it = m_localAssets.find(name); it != m_localAssets.end()) {
            if (usable(it->second, true)) {
                ++m_g.localAssetCount;
                return it->second;
            }
        }
        for (const char* ext : {".vrm", ".glb"}) {
            const std::string pub = fs::Join(m_contentRoot, "Assets/" + name + ext);
            if (usable(pub, false)) return pub;
        }
        // fallback 이 있으면 "이 PC 에 개인 모델이 없다" 는 예상된 경우다 → 참고(note). 없으면 아무것도 안 그려지니 경고.
        Diagnostic& d = hasFallback
                            ? m_diags.Note("play.asset.missing", Fmt("모델 '{}' 가 없어 fallback 을 그린다", name))
                            : m_diags.Warning("play.asset.missing", Fmt("모델 '{}' 를 찾지 못해 아무것도 그리지 않는다", name));
        d.file = file;
        d.mark = mark;
        d.hint = Fmt("공개 모델은 게임 폴더 Assets/{}.vrm (또는 .glb) 에 CREDITS.md 와 함께 둔다. "
                     "개인 모델은 Games/LocalAssets.yaml(저장소에 올라가지 않음)의 assets 에 '{}: <경로>' 를 적는다",
                     name, name);
        return {};
    }

    void LoadLocalAssets() {
        if (m_localLoaded) return;
        m_localLoaded = true;
        // Games/LocalAssets.yaml 하나만 읽는다(게임 폴더 바로 위). 게임 폴더마다 두게 하면
        // .gitignore·asset_guard 가 지켜야 할 자리가 늘어난다.
        for (const std::string& dir : {fs::ParentPath(m_g.dir)}) {
            const std::string path = fs::Join(dir, "LocalAssets.yaml");
            if (!fs::Exists(path)) continue;
            doc::Document d;
            if (!LoadChecked(path, "alice/local-assets/1", d)) return;
            std::map<std::string, std::string> roots;
            if (const Value* r = d.root.Find("roots")) {
                for (const doc::MapEntry& e : r->Entries()) roots[e.key] = e.value.AsString();
            }
            if (const Value* a = d.root.Find("assets")) {
                for (const doc::MapEntry& e : a->Entries()) {
                    std::string p = e.value.AsString();
                    for (const auto& [k, v] : roots) {
                        const std::string token = "{" + k + "}";
                        for (usize at = p.find(token); at != std::string::npos; at = p.find(token)) p.replace(at, token.size(), v);
                    }
                    m_localAssets[e.key] = p;
                }
            }
            return;
        }
    }

    void ApplyFallbacks() {
        for (usize i = 0; i < m_g.actors.size(); ++i) {
            const ActorRt& a = m_g.actors[i];
            if (a.meshFallback.empty()) continue;
            std::vector<std::string> children;
            bool found = false;
            for (ActorRt& c : m_g.actors) {
                if (c.parent != i) continue;
                children.push_back(c.name);
                if (c.name != a.meshFallback) continue;
                found = true;
                if (!a.meshAsset.empty()) c.hiddenByAsset = true;
            }
            if (!found) {
                Diagnostic& d = m_diags.Error("play.asset.fallback_unknown",
                                              Fmt("'{}' 의 fallback '{}' 이라는 자식이 없다", a.name, a.meshFallback));
                d.file = a.meshFile;
                d.mark = a.meshMark;
                const std::string near = ClosestMatch(a.meshFallback, children);
                d.hint = near.empty() ? "fallback 은 이 액터 바로 아래 children 중 하나의 이름이어야 한다"
                                      : Fmt("'{}' 을(를) 말한 것인가?", near);
            }
        }
    }

    void CheckDeriveShadows() {
        std::vector<DeriveEntry> kept;
        for (DeriveEntry& d : m_g.derive) {
            if (m_g.vars.count(d.name)) {
                Diagnostic& diag = m_diags.Error("play.derive.shadows_var",
                                                 Fmt("derive '{}' 가 같은 이름의 변수를 가린다", d.name));
                diag.file = d.expr.file;
                diag.mark = d.expr.mark;
                diag.hint = "derive 는 매 틱 다시 계산되는 값이다. 저장할 상태면 variables 에만, 계산식이면 derive 에만 둬라";
                continue;
            }
            kept.push_back(std::move(d));
        }
        m_g.derive = std::move(kept);
    }

    /// 모든 식(규칙·derive·bind·text)이 읽는 이름이 실제로 있는지. 정적 검사기는 behavior 문서만 보므로
    /// 씬의 bind/text 식 오타는 여기서만 잡힌다. 안 잡으면 실행 중에 물체가 조용히 사라진다.
    void CheckNames() {
        std::set<std::string, std::less<>> known = {"time.delta", "time.now", "time.frame", "math.pi", "app.focused"};
        for (const auto& [k, _] : m_g.vars) known.insert(k);
        for (const DeriveEntry& d : m_g.derive) known.insert(d.name);
        const std::vector<std::string> candidates(known.begin(), known.end());
        std::set<std::string> reported;   // repeat 로 펼친 액터는 같은 식을 여러 번 갖는다 — 한 번만 알린다
        auto check = [&](const CompiledExpr& ce, bool inRepeat = false) {
            if (!ce.expr) return;
            std::set<std::string> names;
            CollectNames(*ce.expr, names);
            std::set<std::string> calls;
            CollectCalls(*ce.expr, calls);
            if (calls.count("repeat.get")) names.insert("repeat.get");
            for (const std::string& n : names) {
                if (n == "repeat.index" || n == "repeat.get") {
                    if (inRepeat) continue;
                    if (!reported.insert(Fmt("{}:{}:{}:{}", ce.file, ce.mark.line, ce.mark.column, n)).second) continue;
                    Diagnostic& d = m_diags.Error("play.repeat.outside",
                                                  Fmt("'{}' 는 repeat 로 펼친 액터 밖에서 읽을 수 없다 (식: {})", n, ce.text));
                    d.file = ce.file;
                    d.mark = ce.mark;
                    d.hint = "그 액터(또는 조상)에 repeat: <표 이름> 을 붙여라. behavior 의 규칙·derive 에서는 "
                             "table.get(\"표\", 행, \"열\") 로 읽는다";
                    continue;
                }
                if (known.count(n)) continue;
                if (!reported.insert(Fmt("{}:{}:{}:{}", ce.file, ce.mark.line, ce.mark.column, n)).second) continue;
                Diagnostic& d = m_diags.Error("play.name.unknown", Fmt("'{}' 라는 값이 없다 (식: {})", n, ce.text));
                d.file = ce.file;
                d.mark = ce.mark;
                const std::string close = ClosestMatch(n, candidates);
                d.hint = close.empty()
                             ? "behavior 의 variables 나 derive 에 선언하라. 읽을 수 있는 기본 값: time.delta, time.now, time.frame, math.pi"
                             : Fmt("'{}' 을(를) 뜻했는가?", close);
            }
        };
        for (const CompiledRule& r : m_g.rules) {
            check(r.when);
            for (const CompiledAction& a : r.actions) check(a.expr);
        }
        for (const DeriveEntry& d : m_g.derive) check(d.expr);
        for (const ActorRt& a : m_g.actors) {
            const bool rep = a.row >= 0;
            for (int i = 0; i < 3; ++i) {
                check(a.bind.position[i], rep);
                check(a.bind.rotation[i], rep);
                check(a.bind.scale[i], rep);
                check(a.bind.target[i], rep);
            }
            check(a.bind.visible, rep);
            check(a.bind.color, rep);
            for (const TextPart& t : a.text) check(t.expr, rep);
        }
    }

    /// derive 끼리의 참조로 위상 정렬한다. 순환이면 진단.
    void SortDerive() {
        std::map<std::string, usize> index;
        for (usize i = 0; i < m_g.derive.size(); ++i) index[m_g.derive[i].name] = i;
        std::vector<int> state(m_g.derive.size(), 0);   // 0 미방문, 1 방문 중, 2 완료
        std::vector<DeriveEntry> sorted;
        std::function<void(usize)> visit = [&](usize i) {
            if (state[i] == 2) return;
            if (state[i] == 1) {
                const DeriveEntry& d = m_g.derive[i];
                Diagnostic& diag = m_diags.Error("play.derive.cycle",
                                                 Fmt("derive '{}' 가 자기 자신을 (간접적으로) 참조한다", d.name));
                diag.file = d.expr.file;
                diag.mark = d.expr.mark;
                diag.hint = "derive 는 이번 틱의 변수 스냅샷에서 계산한다. 이전 틱 값이 필요하면 variables 에 두고 var.compute 로 갱신하라";
                state[i] = 2;
                return;
            }
            state[i] = 1;
            std::set<std::string> names;
            if (m_g.derive[i].expr.expr) CollectNames(*m_g.derive[i].expr.expr, names);
            for (const std::string& n : names) {
                if (auto it = index.find(n); it != index.end()) visit(it->second);
            }
            if (state[i] != 2) {
                state[i] = 2;
                sorted.push_back(m_g.derive[i]);
            }
        };
        for (usize i = 0; i < m_g.derive.size(); ++i) visit(i);
        m_g.derive = std::move(sorted);
    }

    Game::Impl& m_g;
    DiagnosticBag& m_diags;
    std::string m_contentRoot;
    std::set<std::string> m_loadedBehaviors;
    bool m_localLoaded = false;
    std::map<std::string, std::string> m_localAssets;
    std::map<std::string, CompiledExpr> m_compiled;
};

} // namespace

// ── Game ───────────────────────────────────────────────────────────────────
Game::Game(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
Game::~Game() = default;

std::unique_ptr<Game> Game::Load(const std::string& projectDir, DiagnosticBag& diagnostics) {
    auto impl = std::make_unique<Impl>();
    Loader loader(*impl, diagnostics);
    if (!loader.Run(projectDir)) return nullptr;
    impl->ComputeDerived();
    return std::unique_ptr<Game>(new Game(std::move(impl)));
}

void Game::Tick(const std::set<std::string>& held) { m_impl->Step(held); }

void Game::SetFocused(bool focused) { m_impl->focused = focused; }

void Game::BuildFrame(Frame& out) const {
    Impl& g = *m_impl;
    out = Frame{};
    std::vector<Mat4> worlds(g.actors.size());
    std::vector<bool> visible(g.actors.size(), true);
    const ActorRt* bestCam = nullptr;
    Vec3 camPos, camTarget;
    for (usize i = 0; i < g.actors.size(); ++i) {
        const ActorRt& a = g.actors[i];
        const Vec3 p = g.EvalVec3(a.bind.position, a.position, &a);
        const Vec3 r = g.EvalVec3(a.bind.rotation, a.rotation, &a);
        const Vec3 s = g.EvalVec3(a.bind.scale, a.scale, &a);
        Mat4 local = Mat4::TRS(p, r, s);
        bool vis = a.active && !a.hiddenByAsset;
        if (a.bind.visible.expr) {
            Value v;
            vis = vis && g.Eval(a.bind.visible, v, &a) && Truthy(v);
        }
        if (a.parent != static_cast<usize>(-1)) {
            local = local * worlds[a.parent];
            vis = vis && visible[a.parent];
        }
        worlds[i] = local;
        visible[i] = vis;
        if (!vis) continue;

        Vec4 color = a.color;
        if (a.bind.color.expr) {
            Value c;
            if (g.Eval(a.bind.color, c, &a) && c.IsString()) color = math::ParseColor(c.AsString().c_str(), color);
        }
        if (!a.shape.empty()) out.primitives.push_back({a.shape, local, color});
        if (!a.meshAsset.empty()) out.meshes.push_back({a.meshAsset, local, color});
        if (a.hasCamera && (!bestCam || a.priority > bestCam->priority)) {
            bestCam = &a;
            camPos = {local.m[3][0], local.m[3][1], local.m[3][2]};
            camTarget = a.hasTarget || a.bind.target[0].expr ? g.EvalVec3(a.bind.target, a.target, &a)
                                                             : camPos + Vec3{0, 0, 1};
        }
        if (a.hasLight && a.lightType == "directional") {
            const Vec3 fwd = math::Mat4::RotationEuler(r).TransformPoint({0, 0, 1});
            out.light.direction = fwd;
            out.light.color = a.lightColor;
            out.light.intensity = static_cast<float>(a.lightIntensity);
        }
        if (a.hasText) {
            DrawLabel t;
            t.text = g.RenderText(a.text, &a);
            if (t.text.empty()) continue;
            float ax = 0, ay = 0;
            const std::string& an = a.anchor;
            if (an.find("Right") != std::string::npos || an == "right") ax = 1920;
            else if (an == "top" || an == "center" || an == "bottom") ax = 960;
            if (an.starts_with("bottom")) ay = 1080;
            else if (an == "center" || an == "left" || an == "right") ay = 540;
            t.anchorX = ax / 1920.0f;
            t.anchorY = ay / 1080.0f;
            t.offsetX = a.offsetX;
            t.offsetY = a.offsetY;
            t.x = ax + a.offsetX;
            t.y = ay + a.offsetY;
            t.size = a.textSize;
            t.align = a.align;
            t.color = color;
            out.texts.push_back(std::move(t));
        }
    }
    if (bestCam) {
        out.camera.position = camPos;
        out.camera.target = camTarget;
        out.camera.fov = bestCam->fov;
        out.camera.nearZ = bestCam->nearZ;
        out.camera.farZ = bestCam->farZ;
        out.camera.clear = bestCam->clear;
    }
}

Result<Value> Game::Query(std::string_view expression) const {
    DiagnosticBag local;
    ExprPtr e;
    if (!verbs::ParseExpression(expression, e, local)) {
        return local.Items().empty() ? MakeError("play.query.parse", "식을 읽지 못했다") : local.Items().front();
    }
    Impl::Env env(*m_impl);
    return Evaluate(*e, env);
}

std::vector<SoundRequest> Game::TakeSounds() { return std::exchange(m_impl->sounds, {}); }
const std::string& Game::Name() const { return m_impl->name; }
const std::string& Game::Directory() const { return m_impl->dir; }
const std::string& Game::ContentRoot() const { return m_impl->contentRoot; }
u32 Game::LocalAssetCount() const { return m_impl->localAssetCount; }
f64 Game::FixedDelta() const { return m_impl->dt; }
u64 Game::TickCount() const { return m_impl->tick; }
math::Vec2i Game::WindowSize() const { return m_impl->window; }
const std::vector<InputActionInfo>& Game::InputActions() const { return m_impl->inputs; }
const DiagnosticBag& Game::RuntimeDiagnostics() const { return m_impl->runtimeDiags; }

// ── 리플레이 ───────────────────────────────────────────────────────────────
ReplayResult RunReplay(Game& game, std::string_view script, std::string_view until, u64 maxTicks) {
    ReplayResult res;
    struct Step { std::set<std::string> held; u64 ticks = 0; std::string waitFor; };
    std::vector<Step> steps;
    for (std::string_view part : Split(script, ',')) {
        const std::string p = std::string(Trim(part));
        if (p.empty()) continue;
        const usize star = p.find('*');
        const usize at = p.find('@');
        if (star == std::string::npos && at == std::string::npos) {
            res.error = Fmt("'{}' 에 '*틱수' 나 '@조건' 이 없다. 예) Drive*82, -@order == 1", p);
            return res;
        }
        const usize cut = std::min(star, at);
        Step st;
        const std::string names = std::string(Trim(std::string_view(p).substr(0, cut)));
        if (names != "-") {
            for (std::string_view n : Split(names, '+')) st.held.insert(std::string(Trim(n)));
        }
        if (cut == star) st.ticks = static_cast<u64>(std::max(0LL, std::atoll(p.c_str() + star + 1)));
        else st.waitFor = std::string(Trim(std::string_view(p).substr(at + 1)));
        steps.push_back(std::move(st));
    }
    // 조건식이 틀렸으면(오타 등) "참이 되지 않았다" 로 뭉개지 말고 그 진단(코드·힌트)을 그대로 돌려준다.
    bool evalFailed = false;
    auto truthy = [&](std::string_view expr) -> bool {
        Result<Value> v = game.Query(expr);
        if (!v) {
            const Diagnostic& d = v.Error();
            res.error = Fmt("[{}] {} — {}", d.code, d.message, d.hint);
            evalFailed = true;
            return false;
        }
        return Truthy(v.Value());
    };
    auto done = [&]() { return !until.empty() && truthy(until); };
    if (!until.empty()) {
        (void)truthy(until);   // 틱을 돌리기 전에 식부터 확인한다(오타면 바로 진단)
        if (evalFailed) return res;
    }
    for (const Step& st : steps) {
        if (!st.waitFor.empty()) {
            while (!truthy(st.waitFor)) {
                if (evalFailed) return res;
                if (res.ticks >= maxTicks) {
                    res.error = Fmt("{} 틱 안에 '{}' 가 참이 되지 않았다", maxTicks, st.waitFor);
                    return res;
                }
                game.Tick(st.held);
                ++res.ticks;
                if (done()) { res.ok = true; return res; }
                if (evalFailed) return res;
            }
            if (evalFailed) return res;
            continue;
        }
        for (u64 i = 0; i < st.ticks; ++i) {
            if (res.ticks >= maxTicks) {
                res.error = Fmt("리플레이가 최대 {} 틱을 넘는다 (--max-ticks 로 늘릴 수 있다)", maxTicks);
                return res;
            }
            game.Tick(st.held);
            ++res.ticks;
            if (done()) { res.ok = true; return res; }
            if (evalFailed) return res;
        }
    }
    const std::set<std::string> none;
    while (res.ticks < maxTicks && !until.empty()) {
        game.Tick(none);
        ++res.ticks;
        if (done()) { res.ok = true; return res; }
        if (evalFailed) return res;
    }
    if (until.empty()) res.ok = true;
    else res.error = Fmt("{} 틱 안에 '{}' 가 참이 되지 않았다", maxTicks, until);
    return res;
}

} // namespace alice::play
