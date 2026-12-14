// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Play/Eval.h
//
// 조건식(Verbs/Expression)의 **평가기**. 파서는 AST 만 만들고 평가는 여기서 한다(SID-04).
//
// 평가는 부작용이 없다. 이름 읽기와 함수 호출은 IEvalEnv 로만 하고, env 는 틱 시작에
// 찍어 둔 스냅샷을 돌려줘야 한다. 그래야 규칙을 어떤 순서로 평가해도 결과가 같다.
//
// 값은 doc::Value 를 그대로 쓴다: bool / 수(f64) / 문자열. 수는 항상 f64 로 계산한다.
#pragma once

#include "Doc/Value.h"
#include "Foundation/Result.h"
#include "Verbs/Expression.h"

#include <span>
#include <string>
#include <string_view>

namespace alice::play {

using doc::Value;

class IEvalEnv {
public:
    virtual ~IEvalEnv() = default;
    /// 이름 하나를 읽는다. 모르는 이름이면 false.
    virtual bool Read(std::string_view name, Value& out) const = 0;
    /// 함수 호출. 모르는 함수면 false 와 빈 error. 인자가 틀렸으면 false 와 error 메시지.
    virtual bool Call(std::string_view name, std::span<const Value> args, Value& out,
                      std::string& error) const = 0;
};

/// 식을 평가한다. 실패 진단 코드: play.eval.unknown_name, play.eval.unknown_function,
/// play.eval.type, play.eval.call
Result<Value> Evaluate(const verbs::Expr& expr, const IEvalEnv& env);

/// 엔진이 직접 아는 순수 함수(math.*). env 보다 먼저 찾는다. 처리했으면 true.
bool CallBuiltin(std::string_view name, std::span<const Value> args, Value& out,
                 std::string& error);

/// 진리값으로 본다. bool 은 그대로, 수는 0 이 아니면 참, 문자열은 비어 있지 않으면 참.
bool Truthy(const Value& v);

/// 사람이 읽을 문자열. 수는 정수면 정수로, 아니면 최대 6자리.
std::string ToDisplay(const Value& v);

} // namespace alice::play
