// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Tests/Diagnostics_Golden_Tests.cpp
//
// 진단 품질 회귀를 골든 파일로 잡는다.
//
// 왜 일반 테스트로는 부족한가: "에러가 났는가" 만 보는 테스트는 힌트가 사라지거나 위치가
// 한 줄 어긋나거나 오타 제안이 엉뚱해져도 통과한다. 이 엔진에서 진단은 AI 가 스스로 고치는
// 유일한 실마리이므로, 그 회귀는 기능 회귀와 같은 무게다.
//
// 구조
//   Engine/Tests/Golden/<묶음>/<사례>.yaml|.json          망가진 문서 하나
//   Engine/Tests/Golden/<묶음>/<사례>.yaml.golden.json    그 문서의 기대 진단 전부
//
// 입력 문서의 첫 주석 줄에 `expect: <코드>, ...` 를 적는다. 이것은 골든과 별개로 사람이 손으로
// 적는 계약이다. `--update-golden` 은 골든만 다시 쓰고 입력은 건드리지 않으므로, 엔진에서
// 진단 코드가 사라진 상태로 골든을 갱신해도 이 줄이 빨갛게 남는다(안정 식별자 보호).
// 힌트가 있던 진단의 힌트가 비는 것도 갱신으로 덮이지 않는다(절대 규칙 1).
//
// 사례를 더하거나 지우면 Golden/CASES.txt 도 손으로 고친다. 사례가 조용히 빠지는 것을 막는다.
// 입력은 공백 하나가 결함일 수 있다. .editorconfig 가 이 폴더의 공백 정리를 끈다.
//
// 갱신
//   Alice.Tests --filter=DiagnosticsGolden --update-golden
// 갱신한 골든은 PR diff 에 그대로 보인다. 리뷰어는 진단 문구의 변화를 그 diff 로 본다.
//
// 검사 경로는 `alice check` 의 CheckOne 과 같다: 파싱 → 스키마 검증 → (에러가 없을 때만)
// 동사·조건식 2차 검사. CLI 에만 있는 doc.schema.missing / doc.schema.unknown 은
// 이 테스트가 CLI 를 링크하지 않으므로 다루지 않는다.
#include "TestFramework.h"

#include "Doc/Document.h"
#include "Doc/JsonParser.h"
#include "Foundation/FileSystem.h"
#include "Schema/Registry.h"
#include "Schema/SchemaBuilder.h"
#include "Schema/Validator.h"
#include "Verbs/SemanticCheck.h"
#include "Verbs/Verb.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>

namespace {

using namespace alice;

constexpr std::string_view kGoldenSuffix = ".golden.json";
constexpr std::string_view kSuggestionMarker = "' 을(를) 뜻했는가?";
constexpr usize kMinimumCases = 30;

std::string GoldenRoot() { return fs::Join(ALICE_REPO_DIR, "Engine/Tests/Golden"); }

std::string Slashes(std::string s) {
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

/// 골든 루트 기준 상대 경로. 테스트 이름과 골든의 "input" 에 쓴다 — 기계마다 다른 절대 경로가
/// 골든에 들어가면 다른 PC 에서 전부 빨갛게 된다.
std::string RelativeName(const std::string& full) {
    const std::string root = Slashes(GoldenRoot()) + "/";
    const std::string path = Slashes(full);
    return StartsWith(path, root) ? path.substr(root.size()) : path;
}

bool IsGoldenFile(const std::string& path) { return EndsWith(path, kGoldenSuffix); }

bool IsInputFile(const std::string& path) {
    if (IsGoldenFile(path)) return false;
    const std::string ext = fs::Extension(path);
    return ext == ".yaml" || ext == ".yml" || ext == ".json";
}

std::vector<std::string> ListGoldenTree(bool inputs) {
    std::vector<std::string> out;
    for (const std::string& path : fs::ListFiles(GoldenRoot(), {}, true)) {
        if (inputs ? IsInputFile(path) : IsGoldenFile(path)) out.push_back(path);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string StripCarriageReturns(std::string s) {
    s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
    return s;
}

// ── 검사 대상 스키마 ───────────────────────────────────────────────────────
// 코어 스키마는 Alias / Deprecate / 최대 길이 / 풀리지 않는 참조를 하나도 쓰지 않는다.
// 그래도 Validator 는 그 진단들을 내므로, 코어 위에 작은 고정 스키마를 하나 얹어 그 코드들도
// 골든으로 묶는다. 엔진 구현은 건드리지 않는다.
const schema::Registry& GoldenSchemas() {
    static const schema::Registry registry = [] {
        using B = schema::SchemaBuilder;
        schema::Registry r;
        schema::RegisterCoreSchemas(r);
        r.Register(B::Map("alice-test/golden/1")
                       .Title("Golden Fixture")
                       .Field("schema", B::Text(schema::TextFormat::SchemaId), "항상 alice-test/golden/1")
                           .Require()
                       .Field("asset", B::String(), "메시 경로").Alias("model")
                       .Field("color", B::String(), "옛 색 필드").Deprecate("tint")
                       .Field("tint", B::String(), "색")
                       .Field("code", B::String(), "짧은 코드").StringLength(1, 4)
                       .Field("link", B::Ref("alice-test/missing/1").Build(),
                              "등록되지 않은 스키마를 가리킨다")
                       .Build());
        return r;
    }();
    return registry;
}

// ── 진단 → 비교 단위 ───────────────────────────────────────────────────────
struct Record {
    std::string code;
    std::string severity;
    u32         line = 0;
    u32         column = 0;
    std::string path;
    std::string message;
    std::string hint;
    std::string suggestion;   ///< 힌트 속 "'x' 을(를) 뜻했는가?" 의 x. 없으면 빈 문자열
};

/// 오타 제안은 별도 필드가 아니라 힌트 문장 안에 있다. 골든에서는 따로 꺼내 둔다 —
/// 제안이 엉뚱해지는 회귀가 긴 힌트 문장 diff 안에 묻히지 않도록.
std::string ExtractSuggestion(const std::string& hint) {
    const usize marker = hint.find(kSuggestionMarker);
    if (marker == std::string::npos || marker == 0) return {};
    const usize open = hint.rfind('\'', marker - 1);
    if (open == std::string::npos) return {};
    return hint.substr(open + 1, marker - open - 1);
}

Record ToRecord(const Diagnostic& d) {
    Record r;
    r.code       = d.code;
    r.severity   = ToString(d.severity);
    r.line       = d.mark.line;
    r.column     = d.mark.column;
    r.path       = d.path;
    r.message    = d.message;
    r.hint       = d.hint;
    r.suggestion = ExtractSuggestion(d.hint);
    return r;
}

struct Outcome {
    bool                schemaKnown = true;
    std::string         schemaId;
    std::vector<Record> records;
};

/// `alice check` 의 CheckOne 과 같은 순서로 돌린다.
Outcome RunPipeline(const std::string& text, const std::string& name) {
    Outcome out;
    DiagnosticBag bag;

    doc::Document document;
    if (doc::ParseDocument(text, doc::Syntax::Auto, name, document, bag)) {
        out.schemaId = document.SchemaId();
        const schema::Registry& schemas = GoldenSchemas();
        schema::SchemaPtr found = schemas.Find(out.schemaId);
        if (!found) {
            out.schemaKnown = false;
        } else {
            schema::Validate(document.root, *found, schemas, bag);
            if (!bag.HasErrors()) {
                verbs::CheckDocumentSemantics(document.root, verbs::VerbRegistry::Global(),
                                              schemas, bag, name);
            }
        }
    }

    for (const Diagnostic& d : bag.Items()) out.records.push_back(ToRecord(d));
    return out;
}

// ── 골든 JSON ──────────────────────────────────────────────────────────────
// 필드 하나에 줄 하나. 문구 하나가 바뀌면 diff 도 한 줄만 바뀐다.
std::string ToGoldenJson(const std::string& input, const std::vector<Record>& records) {
    std::string out = "{\n  \"input\": ";
    out += JsonQuote(input);
    out += ",\n  \"diagnostics\": [";
    for (usize i = 0; i < records.size(); ++i) {
        const Record& r = records[i];
        out += (i ? ",\n    {\n" : "\n    {\n");
        out += "      \"code\": " + JsonQuote(r.code) + ",\n";
        out += "      \"severity\": " + JsonQuote(r.severity) + ",\n";
        out += "      \"line\": ";
        detail::FormatAppend(out, r.line);
        out += ",\n      \"column\": ";
        detail::FormatAppend(out, r.column);
        out += ",\n";
        out += "      \"path\": " + JsonQuote(r.path) + ",\n";
        out += "      \"message\": " + JsonQuote(r.message) + ",\n";
        out += "      \"hint\": " + JsonQuote(r.hint);
        if (!r.suggestion.empty()) out += ",\n      \"suggestion\": " + JsonQuote(r.suggestion);
        out += "\n    }";
    }
    out += records.empty() ? "]\n}\n" : "\n  ]\n}\n";
    return out;
}

bool ParseGolden(const std::string& text, std::vector<Record>& out, std::string& error) {
    doc::Value root;
    DiagnosticBag bag;
    if (!doc::ParseJson(text, root, bag)) {
        error = bag.Empty() ? std::string("JSON 이 아니다") : bag.Items().front().ToLine();
        return false;
    }
    const doc::Value* list = root.Find("diagnostics");
    if (!list || !list->IsSeq()) {
        error = "\"diagnostics\" 배열이 없다";
        return false;
    }
    for (usize i = 0; i < list->Size(); ++i) {
        const doc::Value& item = list->At(i);
        auto text_of = [&](std::string_view key) -> std::string {
            const doc::Value* v = item.Find(key);
            return (v && v->IsString()) ? v->AsString() : std::string();
        };
        auto number_of = [&](std::string_view key) -> u32 {
            const doc::Value* v = item.Find(key);
            return v ? static_cast<u32>(v->AsInt()) : 0u;
        };
        Record r;
        r.code       = text_of("code");
        r.severity   = text_of("severity");
        r.line       = number_of("line");
        r.column     = number_of("column");
        r.path       = text_of("path");
        r.message    = text_of("message");
        r.hint       = text_of("hint");
        r.suggestion = text_of("suggestion");
        out.push_back(std::move(r));
    }
    return true;
}

/// 입력 머리 주석의 `expect: a, b` 를 읽는다. YAML 은 '#', JSON 은 '//'.
std::vector<std::string> DeclaredCodes(const std::string& text) {
    std::vector<std::string> codes;
    usize pos = 0;
    while (pos < text.size()) {
        usize end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        const std::string_view line = Trim(std::string_view(text).substr(pos, end - pos));
        pos = end + 1;

        std::string_view body;
        if (StartsWith(line, "#")) body = line.substr(1);
        else if (StartsWith(line, "//")) body = line.substr(2);
        else if (line.empty()) continue;
        else break;   // 머리 주석이 끝났다

        body = Trim(body);
        if (!StartsWith(body, "expect:")) continue;
        std::string list(body.substr(7));
        std::replace(list.begin(), list.end(), ',', ' ');
        usize i = 0;
        while (i < list.size()) {
            while (i < list.size() && list[i] == ' ') ++i;
            usize j = i;
            while (j < list.size() && list[j] != ' ') ++j;
            if (j > i) codes.push_back(list.substr(i, j - i));
            i = j;
        }
    }
    return codes;
}

std::string Location(const Record& r) {
    return Fmt("{}:{}", r.line, r.column);
}

/// 골든과 실제를 견준다. 실패 문구는 "무엇이 무너졌는지" 를 이름으로 말한다 —
/// 리뷰어가 diff 를 열기 전에 회귀의 종류를 알도록.
void Compare(test::Context& aliceCtx, const std::vector<Record>& expected,
             const std::vector<Record>& actual) {
    std::map<std::string, int> balance;
    for (const Record& r : expected) balance[r.code] += 1;
    for (const Record& r : actual) balance[r.code] -= 1;
    for (const auto& [code, diff] : balance) {
        if (diff > 0) {
            aliceCtx.Fail("진단 코드가 사라졌다", Fmt("{} (기대보다 {}개 적다)", code, diff),
                          __FILE__, __LINE__);
        } else if (diff < 0) {
            aliceCtx.Fail("골든에 없는 진단이 나왔다",
                          Fmt("{} ({}개 더). 의도한 변화면 --update-golden 으로 갱신하라", code, -diff),
                          __FILE__, __LINE__);
        }
    }

    const usize n = std::min(expected.size(), actual.size());
    for (usize i = 0; i < n; ++i) {
        const Record& e = expected[i];
        const Record& a = actual[i];
        const std::string tag = Fmt("#{} {}", i, e.code);
        if (e.code != a.code) {
            aliceCtx.Fail("진단 순서가 바뀌었다",
                          Fmt("{}: 실제 {}", tag, a.code), __FILE__, __LINE__);
            continue;
        }
        if (e.line != a.line || e.column != a.column) {
            aliceCtx.Fail("진단 위치가 바뀌었다",
                          Fmt("{}: 기대 {}  실제 {}", tag, Location(e), Location(a)),
                          __FILE__, __LINE__);
        }
        if (e.severity != a.severity) {
            aliceCtx.Fail("심각도가 바뀌었다",
                          Fmt("{}: 기대 {}  실제 {}", tag, e.severity, a.severity),
                          __FILE__, __LINE__);
        }
        if (e.path != a.path) {
            aliceCtx.Fail("문서 경로가 바뀌었다",
                          Fmt("{}: 기대 '{}'  실제 '{}'", tag, e.path, a.path), __FILE__, __LINE__);
        }
        if (!e.hint.empty() && a.hint.empty()) {
            aliceCtx.Fail("힌트가 사라졌다", Fmt("{}: 기대 '{}'", tag, e.hint), __FILE__, __LINE__);
        } else if (e.hint != a.hint) {
            aliceCtx.Fail("힌트가 바뀌었다",
                          Fmt("{}:\n    실제: {}\n    기대: {}", tag, a.hint, e.hint),
                          __FILE__, __LINE__);
        }
        if (e.suggestion != a.suggestion) {
            aliceCtx.Fail("오타 제안이 바뀌었다",
                          Fmt("{}: 기대 '{}'  실제 '{}'", tag, e.suggestion, a.suggestion),
                          __FILE__, __LINE__);
        }
        if (e.message != a.message) {
            aliceCtx.Fail("메시지가 바뀌었다",
                          Fmt("{}:\n    실제: {}\n    기대: {}", tag, a.message, e.message),
                          __FILE__, __LINE__);
        }
    }
}

/// 골든에는 힌트가 있었는데 지금은 없는 진단을 모은다. 세 갈래로 본다.
///   1. 같은 코드의 k 번째끼리 — 코드는 그대로인데 힌트만 빈 경우
///   2. 같은 위치(줄:열)끼리 — 힌트 있던 진단이 같은 자리에서 힌트 없는 다른 코드로 바뀐 경우
///   3. 힌트 있는 진단의 개수 — 위 둘로 짝이 안 지어지는 나머지(위치까지 바뀌며 코드가 바뀐 경우)
/// 순서로 짝짓지 않는다 — 진단 순서만 바뀐 갱신을 막지 않도록.
std::vector<std::string> LostHints(const std::vector<Record>& expected, const std::vector<Record>& actual) {
    std::vector<std::string> lost;

    std::map<std::string, std::vector<const Record*>> byCode;
    std::map<std::pair<u32, u32>, std::vector<const Record*>> byLocation;
    for (const Record& r : actual) {
        byCode[r.code].push_back(&r);
        byLocation[{r.line, r.column}].push_back(&r);
    }

    std::map<std::string, usize> seen;
    for (const Record& e : expected) {
        const usize k = seen[e.code]++;
        if (e.hint.empty()) continue;

        const auto code = byCode.find(e.code);
        if (code != byCode.end() && k < code->second.size()) {
            if (code->second[k]->hint.empty()) lost.push_back(e.code);
            continue;
        }
        // 그 코드가 사라졌다. 같은 자리에 무엇이 남았는지 본다.
        const auto here = byLocation.find({e.line, e.column});
        if (here == byLocation.end()) continue;
        const bool anyHint = std::any_of(here->second.begin(), here->second.end(),
                                         [](const Record* r) { return !r->hint.empty(); });
        if (!anyHint) {
            lost.push_back(Fmt("{} @{} → {}", e.code, Location(e), here->second.front()->code));
        }
    }

    auto hinted = [](const std::vector<Record>& records) {
        return static_cast<usize>(std::count_if(records.begin(), records.end(),
                                                [](const Record& r) { return !r.hint.empty(); }));
    };
    if (lost.empty() && hinted(actual) < hinted(expected)) {
        lost.push_back(Fmt("힌트 있는 진단 {}개 → {}개", hinted(expected), hinted(actual)));
    }
    return lost;
}

void RunCase(test::Context& aliceCtx, const std::string& inputPath, const std::string& name) {
    Result<std::string> read = fs::ReadTextFile(inputPath);
    ALICE_REQUIRE_MSG(read.IsOk(), Fmt("입력을 읽지 못했다: {}", inputPath));
    const std::string text = StripCarriageReturns(*read);

    const Outcome outcome = RunPipeline(text, name);
    ALICE_REQUIRE_MSG(outcome.schemaKnown,
                      Fmt("'{}' 는 등록되지 않은 스키마다. 골든 입력은 검증까지 가야 한다", outcome.schemaId));

    // 1) 사람이 적은 계약: 이 문서가 내야 하는 코드.
    const std::vector<std::string> declared = DeclaredCodes(text);
    ALICE_CHECK_MSG(!declared.empty(), "입력 머리 주석에 'expect: <진단 코드>' 가 없다");
    for (const std::string& code : declared) {
        const bool found = std::any_of(outcome.records.begin(), outcome.records.end(),
                                       [&](const Record& r) { return r.code == code; });
        ALICE_CHECK_MSG(found, Fmt("입력이 기대하는 진단 '{}' 가 나오지 않았다 — 코드는 안정 식별자다", code));
    }

    // 2) 골든: 진단 전부의 모양.
    const std::string goldenPath = inputPath + std::string(kGoldenSuffix);
    const std::string actualText = ToGoldenJson(name, outcome.records);
    Result<std::string> golden = fs::ReadTextFile(goldenPath);
    const std::string goldenText = golden.IsOk() ? StripCarriageReturns(*golden) : std::string();

    if (test::UpdateGolden()) {
        // 힌트가 있던 진단에서 힌트가 사라지는 것은 갱신으로 덮을 수 있는 변화가 아니다(절대 규칙 1).
        // 정말 의도했다면 그 골든을 지우고 다시 만들어 리뷰어가 "새 골든" 으로 보게 한다.
        std::vector<Record> previous;
        std::string ignored;
        if (golden.IsOk() && ParseGolden(goldenText, previous, ignored)) {
            const std::vector<std::string> lost = LostHints(previous, outcome.records);
            for (const std::string& code : lost) {
                aliceCtx.Fail("힌트가 사라졌다 — --update-golden 으로 덮지 않는다",
                              Fmt("{}. 의도했다면 {}{} 를 지우고 다시 만들라", code, name, kGoldenSuffix),
                              __FILE__, __LINE__);
            }
            if (!lost.empty()) return;
        }
        if (!golden.IsOk() || goldenText != actualText) {
            const Status written = fs::WriteTextFile(goldenPath, actualText);
            ALICE_REQUIRE_MSG(written.IsOk(), Fmt("골든을 쓰지 못했다: {}", goldenPath));
            std::fprintf(stderr, "  golden 갱신: %s%s\n", name.c_str(), kGoldenSuffix.data());
        }
        return;
    }

    ALICE_REQUIRE_MSG(golden.IsOk(),
                      Fmt("골든이 없다: {}{}. --update-golden 으로 만들고 내용을 확인하라",
                          name, kGoldenSuffix));

    std::vector<Record> expected;
    std::string error;
    ALICE_REQUIRE_MSG(ParseGolden(goldenText, expected, error), Fmt("골든을 읽지 못했다: {}", error));

    const usize before = aliceCtx.Failures().size();
    Compare(aliceCtx, expected, outcome.records);
    if (aliceCtx.Failures().size() == before) {
        // 내용은 같은데 글자가 다르면 손으로 고친 골든이다. 다음 갱신에서 잡음 diff 가 된다.
        ALICE_CHECK_MSG(goldenText == actualText,
                        "골든이 정규형이 아니다. --update-golden 으로 다시 써라");
    }
}

// 사례마다 테스트 하나. --filter=DiagnosticsGolden.Yaml/ 처럼 묶음만 돌릴 수 있다.
[[maybe_unused]] const bool g_casesRegistered = [] {
    for (const std::string& input : ListGoldenTree(true)) {
        const std::string name = RelativeName(input);
        test::Registry::Instance().Add("DiagnosticsGolden", name,
                                       [input, name](test::Context& ctx) { RunCase(ctx, input, name); });
    }
    return true;
}();

/// 반드시 어느 골든 사례가 내야 하는 코드. 문서로 낼 수 있는 Doc·Schema·Verbs 진단 전부다.
/// 여기서 빠지는 것은 문서로 닿지 않는 등록 시점 진단(schema.duplicate_id, verb.empty_id,
/// verb.duplicate_id)과 CLI 에만 있는 doc.schema.* 다.
const std::vector<std::string>& StableCodes() {
    static const std::vector<std::string> codes = {
        // Doc / YAML
        "doc.parse.tab_indent", "doc.parse.multi_document", "doc.parse.trailing_content",
        "doc.parse.directive_unsupported", "doc.parse.unexpected_indent",
        "doc.parse.complex_key_unsupported", "doc.parse.expected_key", "doc.parse.empty_key",
        "doc.parse.block_scalar_indicator", "doc.parse.value_eaten_by_comment",
        "doc.parse.duplicate_key", "doc.parse.flow_trailing", "doc.parse.scalar_trailing",
        "doc.parse.anchor_unsupported", "doc.parse.alias_unsupported", "doc.parse.tag_unsupported",
        "doc.parse.flow_unterminated", "doc.parse.flow_expected_separator",
        "doc.parse.flow_expected_colon", "doc.parse.unterminated_string", "doc.parse.bad_escape",
        "doc.parse.too_deep",
        // Doc / JSON
        "doc.json.empty", "doc.json.trailing", "doc.json.unterminated_comment",
        "doc.json.unexpected_end", "doc.json.bad_literal", "doc.json.unexpected_char",
        "doc.json.bad_number", "doc.json.bad_escape", "doc.json.unterminated_string",
        "doc.json.unterminated_object", "doc.json.expected_key", "doc.json.expected_colon",
        "doc.json.duplicate_key", "doc.json.expected_separator", "doc.json.unterminated_array",
        "doc.json.too_deep",
        // Schema
        "schema.unresolved_ref", "schema.type_mismatch", "schema.union_no_match",
        "schema.renamed_field", "schema.unknown_field", "schema.missing_field",
        "schema.deprecated_field", "schema.too_few_items", "schema.too_many_items",
        "schema.enum_mismatch", "schema.string_too_short", "schema.string_too_long",
        "schema.bad_format", "schema.out_of_range",
        // Verbs / 조건식
        "verb.action_not_map", "verb.action_multiple_keys", "verb.unknown",
        "expr.empty", "expr.bad_number", "expr.unterminated_string", "expr.assignment", "expr.unexpected_char",
        "expr.trailing", "expr.expected_name", "expr.unclosed_call", "expr.unclosed_paren",
        "expr.expected_value", "expr.function_not_called", "expr.property_called",
        "expr.wrong_arity", "expr.unknown_name",
    };
    return codes;
}

} // namespace

ALICE_TEST(DiagnosticsGoldenSuite, HasEnoughCases) {
    const usize count = ListGoldenTree(true).size();
    ALICE_CHECK_MSG(count >= kMinimumCases,
                    Fmt("골든 입력이 {}개다. 최소 {}개가 있어야 한다 ({})", count, kMinimumCases, GoldenRoot()));
}

ALICE_TEST(DiagnosticsGoldenSuite, EveryGoldenHasAnInput) {
    // 입력을 지우고 골든만 남기면 그 진단은 조용히 보호 밖으로 나간다.
    for (const std::string& golden : ListGoldenTree(false)) {
        const std::string input = golden.substr(0, golden.size() - kGoldenSuffix.size());
        ALICE_CHECK_MSG(fs::IsFile(input), Fmt("입력 없는 골든: {}", RelativeName(golden)));
    }
}

ALICE_TEST(DiagnosticsGoldenSuite, ManifestListsEveryCase) {
    // 사례 하나를 입력·골든째로 지우면 사례별 테스트는 그냥 사라지고, 코드가 다른 사례에도
    // 있으면 StableCodes 도 초록이다. 손으로 관리하는 목록과 실제 파일을 맞춰 본다.
    // --update-golden 은 이 목록을 쓰지 않는다.
    const std::string manifestPath = fs::Join(GoldenRoot(), "CASES.txt");
    Result<std::string> read = fs::ReadTextFile(manifestPath);
    ALICE_REQUIRE_MSG(read.IsOk(), Fmt("사례 목록이 없다: {}", manifestPath));

    std::set<std::string> listed;
    const std::string text = StripCarriageReturns(*read);
    usize pos = 0;
    while (pos < text.size()) {
        usize end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        const std::string_view line = Trim(std::string_view(text).substr(pos, end - pos));
        pos = end + 1;
        if (line.empty() || StartsWith(line, "#")) continue;
        listed.insert(std::string(line));
    }

    std::set<std::string> present;
    for (const std::string& input : ListGoldenTree(true)) present.insert(RelativeName(input));

    for (const std::string& name : listed) {
        ALICE_CHECK_MSG(present.count(name) != 0,
                        Fmt("CASES.txt 의 사례가 없다: {} — 지운 것이 의도라면 목록에서도 지워라", name));
    }
    for (const std::string& name : present) {
        ALICE_CHECK_MSG(listed.count(name) != 0,
                        Fmt("CASES.txt 에 없는 사례: {} — 목록에 추가하라", name));
    }
}

ALICE_TEST(DiagnosticsGoldenSuite, WhitespaceSensitiveInputsAreIntact) {
    // 이 두 입력은 공백 자체가 결함이다. 편집기가 저장하며 탭을 공백으로 바꾸거나 끝 공백을 지우고
    // 마지막 줄바꿈을 넣으면 진단 위치가 바뀌고, --update-golden 은 그 위치를 그대로 받아 적는다.
    // .editorconfig 가 막지만, 막지 못한 편집기에 대비해 바이트를 직접 고정한다.
    struct Fragile {
        const char*      name;
        std::string_view bytes;
    };
    static constexpr Fragile kFragile[] = {
        {"Yaml/tab_indent.yaml",
         "# expect: doc.parse.tab_indent\nschema: alice/material/1\nname: Steel\nparams:\n\tmetallic: 1.0\n"},
        {"Json/unexpected_end.json",
         "// expect: doc.json.unexpected_end\n{ \"schema\": \"alice/material/1\", \"name\": "},
    };
    for (const Fragile& f : kFragile) {
        Result<std::string> read = fs::ReadTextFile(fs::Join(GoldenRoot(), f.name));
        ALICE_CHECK_MSG(read.IsOk(), Fmt("입력이 없다: {}", f.name));
        if (read.IsErr()) continue;
        ALICE_CHECK_MSG(*read == f.bytes,
                        Fmt("{} 의 바이트가 바뀌었다. 탭·끝 공백·마지막 줄바꿈이 결함 자체다 — 편집기 저장을 되돌려라",
                            f.name));
    }
}

ALICE_TEST(DiagnosticsGoldenSuite, StableCodesAreAllCovered) {
    // 사례 파일이 통째로 지워져도, 엔진에서 코드가 사라져도 여기서 잡힌다.
    std::set<std::string> produced;
    for (const std::string& input : ListGoldenTree(true)) {
        Result<std::string> read = fs::ReadTextFile(input);
        if (read.IsErr()) continue;
        for (const Record& r : RunPipeline(StripCarriageReturns(*read), RelativeName(input)).records) {
            produced.insert(r.code);
        }
    }
    for (const std::string& code : StableCodes()) {
        ALICE_CHECK_MSG(produced.count(code) != 0,
                        Fmt("어느 골든 사례도 '{}' 를 내지 않는다", code));
    }
}
