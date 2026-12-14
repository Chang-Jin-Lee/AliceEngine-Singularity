// SPDX-License-Identifier: MIT
// `alice play` — 게임을 창 없이 굴려 판정과 상태를 확인한다.
//
// AI 가 게임 로직을 고친 뒤 "정말 맞는가"를 화면 없이 확인하는 입구다. 같은 Play 런타임을
// 창 플레이어도 쓰므로, 여기서 맞으면 화면에서도 같은 결과가 나온다.
//
//   alice play Games/PuddingBrake --replay=Drive*82 --until="state == \"stamp\"" --print=x,score
//   (값은 반드시 --이름=값. CLI 파서는 '--이름 값' 을 '--이름=true' 와 '값' 으로 읽는다)
//   alice play Games/PuddingBrake --check           # 로딩·검증만
#include "Commands.h"

#include "Foundation/StringUtil.h"
#include "Play/Eval.h"
#include "Play/Game.h"

namespace alice::cli {

int RunPlay(const Args& args) {
    if (args.Positional().empty()) {
        PrintError("게임 폴더를 주십시오. 예) alice play Games/PuddingBrake --check");
        return 2;
    }
    const std::string dir = args.Positional().front();
    DiagnosticBag diags;
    std::unique_ptr<play::Game> game = play::Game::Load(dir, diags);

    std::string json = "{\"ok\":";
    auto finishDiagnostics = [&](const DiagnosticBag& bag) {
        for (const Diagnostic& d : bag.Items()) PrintLine(d.ToPretty());
    };

    if (!game) {
        finishDiagnostics(diags);
        PrintError(Fmt("'{}' 를 불러오지 못했다 (오류 {}개)", dir, static_cast<u64>(diags.ErrorCount())));
        json += "false,\"stage\":\"load\",\"diagnostics\":" + diags.ToJsonObject() + "}";
        PrintJson(json);
        return 1;
    }
    finishDiagnostics(diags);   // 경고
    if (args.Has("check")) {
        PrintLine(Fmt("{}: 불러오기·검증 통과 (고정 스텝 {}Hz)", game->Name(),
                      static_cast<i64>(1.0 / game->FixedDelta() + 0.5)));
        if (game->LocalAssetCount() > 0) {
            PrintLine(Fmt("  개인 모델 {}개를 이 PC 의 LocalAssets.yaml 에서 쓴다 (저장소에는 없다)",
                          static_cast<u64>(game->LocalAssetCount())));
        }
    }

    bool ok = true;
    std::string replayJson = "null";
    if (args.Has("replay") || args.Has("until")) {
        const std::string script = args.Get("replay");
        const std::string until = args.Get("until");
        for (const char* flag : {"replay", "until", "print"}) {
            if (args.Has(flag) && args.Get(flag) == "true") {
                Diagnostic d = MakeError("cli.play.flag_value", Fmt("--{} 에 값이 없다", flag),
                                         Fmt("값은 붙여 쓴다: --{}=값 (예: --replay=Drive*82). "
                                             "'--{} 값' 처럼 띄우면 값이 빠진다", flag, flag));
                PrintLine(d.ToPretty());
                return 2;
            }
        }
        const u64 maxTicks = static_cast<u64>(args.GetInt("max-ticks", 60 * 120));
        play::ReplayResult r = play::RunReplay(*game, script, until, maxTicks);
        ok = r.ok;
        PrintLine(Fmt("리플레이: {} 틱 ({}초) {}", r.ticks,
                      static_cast<f64>(r.ticks) * game->FixedDelta(), r.ok ? std::string("완료") : r.error));
        replayJson = Fmt("{\"ticks\":{},\"ok\":{},\"error\":{}}", r.ticks, r.ok ? "true" : "false",
                         JsonQuote(r.error));
    }

    std::string values = "{";
    if (args.Has("print")) {
        bool first = true;
        const std::string printList = args.Get("print");   // Split 은 원본을 가리키므로 살려 둔다
        for (std::string_view name : Split(printList, ',')) {
            const std::string n(Trim(name));
            if (n.empty()) continue;
            Result<play::Value> v = game->Query(n);
            const std::string shown = v ? play::ToDisplay(v.Value()) : ("오류: " + v.Error().message);
            PrintLine(Fmt("  {} = {}", n, shown));
            if (!first) values += ',';
            first = false;
            values += JsonQuote(n) + ":";
            if (!v) values += "null";
            else if (v.Value().IsNumber()) values += play::ToDisplay(v.Value());
            else if (v.Value().IsBool()) values += v.Value().AsBool() ? "true" : "false";
            else values += JsonQuote(play::ToDisplay(v.Value()));
        }
    }
    values += "}";

    const DiagnosticBag& rt = game->RuntimeDiagnostics();
    finishDiagnostics(rt);
    if (rt.HasErrors()) ok = false;

    json += ok ? "true" : "false";
    json += ",\"game\":" + JsonQuote(game->Name());
    json += Fmt(",\"tickRate\":{}", static_cast<i64>(1.0 / game->FixedDelta() + 0.5));
    json += ",\"replay\":" + replayJson + ",\"values\":" + values;
    json += ",\"loadDiagnostics\":" + diags.ToJsonObject();
    json += ",\"runtimeDiagnostics\":" + rt.ToJsonObject() + "}";
    PrintJson(json);
    return ok ? 0 : 1;
}

} // namespace alice::cli
