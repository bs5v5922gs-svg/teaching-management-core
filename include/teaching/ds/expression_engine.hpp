#pragma once

// ADT (D,R,P)：D 为运算符、数值和变量词元，R 为优先级及表达式次序，P 为检验、转换和求值。
// 括号检验、转后缀和单次求值均为 O(n) 时间、O(n) 空间（不含变量查询）。
#include "stack_queue.hpp"

#include <cmath>
#include <optional>
#include <string>
#include <string_view>

namespace teaching::ds {

struct ExpressionToken {
    std::string text;
    char operation = '\0';
    std::optional<double> number;
};
struct ExpressionResult { double value; std::size_t steps; };

class ExpressionEngine {
public:
    using Postfix = SeqList<ExpressionToken>;

    static bool balanced(std::string_view expression) {
        Stack<char> parentheses;
        for (char ch : expression) {
            if (ch == '(') parentheses.push(ch);
            else if (ch == ')') {
                if (parentheses.empty()) return false;
                parentheses.pop();
            }
        }
        return parentheses.empty();
    }

    static Postfix toPostfix(std::string_view infix) {
        Postfix result;
        Stack<char> operators;
        bool expect_value = true;
        for (std::size_t i = 0; i < infix.size();) {
            const char ch = infix[i];
            if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') { ++i; continue; }
            if (digit(ch) || ch == '.' || letter(ch)) {
                if (!expect_value) throw std::invalid_argument("表达式缺少运算符。");
                const auto first = i;
                if (letter(ch)) {
                    do { ++i; } while (i < infix.size() && (letter(infix[i]) || digit(infix[i])));
                    result.push_back({std::string(infix.substr(first, i - first)), '\0', std::nullopt});
                } else {
                    i = numberEnd(infix, i);
                    const std::string text(infix.substr(first, i - first));
                    try {
                        std::size_t used = 0;
                        const double value = std::stod(text, &used);
                        if (used != text.size() || !std::isfinite(value)) throw std::out_of_range("number");
                        result.push_back({text, '\0', value});
                    } catch (const std::logic_error&) {
                        throw std::invalid_argument("公式包含无效数字。");
                    }
                }
                expect_value = false;
                continue;
            }
            ++i;
            if (ch == '(') {
                if (!expect_value) throw std::invalid_argument("左括号前缺少运算符。");
                operators.push(ch);
            } else if (ch == ')') {
                if (expect_value) throw std::invalid_argument("右括号前缺少操作数。");
                while (!operators.empty() && operators.top() != '(') emit(operators, result);
                if (operators.empty()) throw std::invalid_argument("括号不平衡。");
                operators.pop();
            } else {
                if (ch != '+' && ch != '-' && ch != '*' && ch != '/') throw std::invalid_argument("公式含不支持的字符。");
                if (expect_value) {
                    if (ch != '+' && ch != '-') throw std::invalid_argument("运算符前缺少操作数。");
                    operators.push(ch == '-' ? '~' : '@');
                } else {
                    while (!operators.empty() && operators.top() != '(' && precedence(operators.top()) >= precedence(ch)) {
                        emit(operators, result);
                    }
                    operators.push(ch);
                    expect_value = true;
                }
            }
        }
        if (expect_value) throw std::invalid_argument("表达式缺少操作数。");
        while (!operators.empty()) {
            if (operators.top() == '(') throw std::invalid_argument("括号不平衡。");
            emit(operators, result);
        }
        return result;
    }

    template<class Lookup>
    static ExpressionResult evaluate(const Postfix& postfix, Lookup lookup) {
        Stack<double> values;
        std::size_t steps = 0;
        for (const auto& token : postfix) {
            ++steps;
            if (!token.operation) {
                const auto value = token.number ? token.number : lookup(token.text);
                if (!value) throw std::invalid_argument("缺少变量 " + token.text + " 的值。");
                if (!std::isfinite(*value)) throw std::invalid_argument("变量必须是有限数字。");
                values.push(*value);
                continue;
            }
            if (values.empty()) throw std::invalid_argument("后缀表达式缺少操作数。");
            const double right = values.top();
            values.pop();
            if (token.operation == '@' || token.operation == '~') {
                values.push(token.operation == '~' ? -right : right);
                continue;
            }
            if (values.empty()) throw std::invalid_argument("后缀表达式缺少操作数。");
            const double left = values.top();
            values.pop();
            const auto result = binary(token.operation, left, right);
            if (!std::isfinite(result)) throw std::invalid_argument("公式计算结果溢出。");
            values.push(result);
        }
        if (values.size() != 1) throw std::invalid_argument("无效的后缀表达式。");
        return {values.top(), steps};
    }

private:
    static bool digit(char ch) { return ch >= '0' && ch <= '9'; }
    static bool letter(char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_'; }
    static int precedence(char ch) { return ch == '~' || ch == '@' ? 3 : ch == '*' || ch == '/' ? 2 : 1; }
    static std::size_t numberEnd(std::string_view str, std::size_t end) {
        while (end < str.size() && digit(str[end])) ++end;
        if (end < str.size() && str[end] == '.') {
            ++end;
            while (end < str.size() && digit(str[end])) ++end;
        }
        if (end < str.size() && (str[end] == 'e' || str[end] == 'E')) {
            ++end;
            if (end < str.size() && (str[end] == '+' || str[end] == '-')) ++end;
            while (end < str.size() && digit(str[end])) ++end;
        }
        return end;
    }
    static void emit(Stack<char>& operators, Postfix& result) {
        const auto ch = operators.top();
        operators.pop();
        result.push_back({ch == '~' ? "u-" : ch == '@' ? "u+" : std::string(1, ch), ch, std::nullopt});
    }
    static double binary(char op, double left, double right) {
        switch (op) {
            case '+': return left + right;
            case '-': return left - right;
            case '*': return left * right;
            case '/':
                if (right == 0) throw std::invalid_argument("公式不能除以零。");
                return left / right;
            default: throw std::invalid_argument("未知运算符。");
        }
    }
};

}  // namespace teaching::ds
