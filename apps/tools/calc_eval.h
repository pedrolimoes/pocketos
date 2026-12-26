// Expression evaluator of the calculator. Plain C++, no UI or OS dependency.
#pragma once
#include <string>

namespace pos::calc {

enum class Status { Ok, Empty, Incomplete, Syntax, DivideByZero, TooLarge };
struct Result { Status status; double value; };

// Grammar: numbers, + - * /, unary signs, parentheses (missing closing ones are
// assumed at the end), postfix %, and 'A' for the previous answer. A number
// next to a parenthesis multiplies. Percent of a sum follows pocket
// calculators: 200+10% is 220, while 200*10% is 20.
Result evaluate(const std::string &expression, double answer = 0);

// Twelve significant digits, without binary rounding noise or trailing zeros.
std::string format_number(double value);
const char *message(Status status);

}  // namespace pos::calc
