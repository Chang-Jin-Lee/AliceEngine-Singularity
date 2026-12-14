// SPDX-License-Identifier: MIT
#include "Play/Eval.h"

#include "Foundation/StringUtil.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace alice::play {
namespace {

Diagnostic EvalError(std::string code, std::string message, std::string hint,
                     const verbs::Expr& at) {
    Diagnostic d = MakeError(std::move(code), std::move(message), std::move(hint));
    d.mark = at.mark;
    return d;
}

bool IsNum(const Value& v) { return v.IsNumber(); }
f64 Num(const Value& v) { return v.AsFloat(); }

bool NeedNumbers(std::span<const Value> args, std::string& error, std::string_view fn) {
    for (const Value& a : args) {
        if (!IsNum(a)) {
            error = Fmt("{} 의 인자는 수여야 하는데 {} 가 왔다", fn, doc::ToString(a.GetKind()));
            return false;
        }
    }
    return true;
}

} // namespace

bool Truthy(const Value& v) {
    if (v.IsBool()) return v.AsBool();
    if (v.IsNumber()) return Num(v) != 0.0;
    if (v.IsString()) return !v.AsString().empty();
    return false;
}

std::string ToDisplay(const Value& v) {
    if (v.IsBool()) return v.AsBool() ? "true" : "false";
    if (v.IsString()) return v.AsString();
    if (v.IsNumber()) {
        const f64 n = Num(v);
        char buf[64];
        if (std::floor(n) == n && std::fabs(n) < 1e15) {
            std::snprintf(buf, sizeof buf, "%.0f", n);
        } else {
            std::snprintf(buf, sizeof buf, "%.6g", n);
        }
        return buf;
    }
    return {};
}

bool CallBuiltin(std::string_view name, std::span<const Value> args, Value& out,
                 std::string& error) {
    auto arity = [&](usize lo, usize hi) {
        if (args.size() < lo || args.size() > hi) {
            error = Fmt("{} 는 인자를 {}~{}개 받는데 {}개가 왔다", name, static_cast<u64>(lo),
                        static_cast<u64>(hi), static_cast<u64>(args.size()));
            return false;
        }
        return true;
    };

    // select 는 수가 아닌 값도 고른다. 조건이 참이면 둘째, 아니면 셋째.
    if (name == "math.select") {
        if (!arity(3, 3)) return false;
        out = Truthy(args[0]) ? args[1] : args[2];
        return true;
    }

    using F1 = f64 (*)(f64);
    struct One { std::string_view n; F1 f; };
    static const One kOne[] = {
        {"math.abs",   [](f64 x) { return std::fabs(x); }},
        {"math.sin",   [](f64 x) { return std::sin(x); }},
        {"math.cos",   [](f64 x) { return std::cos(x); }},
        {"math.sqrt",  [](f64 x) { return std::sqrt(std::max(0.0, x)); }},
        {"math.floor", [](f64 x) { return std::floor(x); }},
        {"math.ceil",  [](f64 x) { return std::ceil(x); }},
        {"math.round", [](f64 x) { return std::round(x); }},
        {"math.sign",  [](f64 x) { return x > 0 ? 1.0 : (x < 0 ? -1.0 : 0.0); }},
    };
    for (const One& o : kOne) {
        if (name == o.n) {
            if (!arity(1, 1) || !NeedNumbers(args, error, name)) return false;
            out = Value{o.f(Num(args[0]))};
            return true;
        }
    }
    if (name == "math.min" || name == "math.max") {
        if (!arity(2, 2) || !NeedNumbers(args, error, name)) return false;
        out = Value{name == "math.min" ? std::min(Num(args[0]), Num(args[1]))
                                       : std::max(Num(args[0]), Num(args[1]))};
        return true;
    }
    if (name == "math.clamp") {
        if (!arity(3, 3) || !NeedNumbers(args, error, name)) return false;
        out = Value{std::clamp(Num(args[0]), Num(args[1]), std::max(Num(args[1]), Num(args[2])))};
        return true;
    }
    if (name == "math.clamp01") {
        if (!arity(1, 1) || !NeedNumbers(args, error, name)) return false;
        out = Value{std::clamp(Num(args[0]), 0.0, 1.0)};
        return true;
    }
    if (name == "math.lerp") {
        if (!arity(3, 3) || !NeedNumbers(args, error, name)) return false;
        out = Value{Num(args[0]) + (Num(args[1]) - Num(args[0])) * Num(args[2])};
        return true;
    }
    return false;
}

Result<Value> Evaluate(const verbs::Expr& e, const IEvalEnv& env) {
    using verbs::ExprKind;
    switch (e.kind) {
    case ExprKind::Literal:
        if (e.literal.IsNumber()) return Value{e.literal.AsFloat()};
        return e.literal;

    case ExprKind::Identifier:
    case ExprKind::Member: {
        const std::string name = e.QualifiedName();
        if (name == "math.pi") return Value{3.14159265358979323846};
        Value out;
        if (!name.empty() && env.Read(name, out)) return out;
        return EvalError("play.eval.unknown_name", Fmt("'{}' 를 읽을 수 없다", e.ToText()),
                         "behavior 의 variables/derive 에 선언했는지, `alice verbs --json` 의 "
                         "symbols 목록에 있는 이름인지 확인하라", e);
    }

    case ExprKind::Call: {
        if (e.children.empty() || !e.children[0]) {
            return EvalError("play.eval.call", "호출 대상이 없다", "함수 이름을 적어라. 예) math.abs(x)", e);
        }
        const std::string name = e.children[0]->QualifiedName();
        std::vector<Value> args;
        args.reserve(e.children.size() - 1);
        for (usize i = 1; i < e.children.size(); ++i) {
            Result<Value> a = Evaluate(*e.children[i], env);
            if (!a) return a;
            args.push_back(std::move(a.Value()));
        }
        Value out;
        std::string error;
        if (CallBuiltin(name, args, out, error)) return out;
        if (error.empty() && env.Call(name, args, out, error)) return out;
        if (!error.empty()) {
            return EvalError("play.eval.call", Fmt("{}: {}", e.ToText(), error),
                             "인자 개수와 종류를 `alice verbs --json` 의 symbols 설명과 맞춰라", e);
        }
        return EvalError("play.eval.unknown_function", Fmt("'{}' 는 실행할 수 없는 함수다", name),
                         "`alice verbs --json` 의 symbols 에서 실행 지원 함수를 확인하라", e);
    }

    case ExprKind::Unary: {
        if (e.children.empty() || !e.children[0]) break;
        Result<Value> v = Evaluate(*e.children[0], env);
        if (!v) return v;
        if (e.op == "not") return Value{!Truthy(v.Value())};
        if (e.op == "-") {
            if (!IsNum(v.Value())) {
                return EvalError("play.eval.type", Fmt("'-' 는 수에만 쓸 수 있다: {}", e.ToText()),
                                 "수 변수에만 부호를 붙여라", e);
            }
            return Value{-Num(v.Value())};
        }
        break;
    }

    case ExprKind::Binary: {
        if (e.children.size() < 2 || !e.children[0] || !e.children[1]) break;
        Result<Value> l = Evaluate(*e.children[0], env);
        if (!l) return l;
        // and / or 는 단락 평가 — 오른쪽이 틀린 이름이어도 왼쪽이 결정하면 묻지 않는다.
        if (e.op == "and" && !Truthy(l.Value())) return Value{false};
        if (e.op == "or" && Truthy(l.Value())) return Value{true};
        Result<Value> r = Evaluate(*e.children[1], env);
        if (!r) return r;
        const Value& a = l.Value();
        const Value& b = r.Value();
        if (e.op == "and" || e.op == "or") return Value{Truthy(b)};

        if (e.op == "==" || e.op == "!=") {
            bool eq;
            if (IsNum(a) && IsNum(b)) eq = Num(a) == Num(b);
            else if (a.IsString() && b.IsString()) eq = a.AsString() == b.AsString();
            else if (a.IsBool() && b.IsBool()) eq = a.AsBool() == b.AsBool();
            else eq = false;
            return Value{e.op == "==" ? eq : !eq};
        }
        if (e.op == "+" && (a.IsString() || b.IsString())) {
            return Value{ToDisplay(a) + ToDisplay(b)};
        }
        if (!IsNum(a) || !IsNum(b)) {
            return EvalError("play.eval.type",
                             Fmt("'{}' 의 양쪽은 수여야 한다: {} {} {}", e.op,
                                 doc::ToString(a.GetKind()), e.op, doc::ToString(b.GetKind())),
                             "문자열은 == / != 로만 비교한다. 수 비교는 수 변수끼리 하라", e);
        }
        const f64 x = Num(a), y = Num(b);
        if (e.op == "<")  return Value{x < y};
        if (e.op == "<=") return Value{x <= y};
        if (e.op == ">")  return Value{x > y};
        if (e.op == ">=") return Value{x >= y};
        if (e.op == "+")  return Value{x + y};
        if (e.op == "-")  return Value{x - y};
        if (e.op == "*")  return Value{x * y};
        if (e.op == "/")  return Value{y == 0.0 ? 0.0 : x / y};
        if (e.op == "%")  return Value{y == 0.0 ? 0.0 : std::fmod(x, y)};
        break;
    }
    }
    return EvalError("play.eval.type", Fmt("평가할 수 없는 식: {}", e.ToText()),
                     "식의 문법을 `alice check` 로 먼저 확인하라", e);
}

} // namespace alice::play
