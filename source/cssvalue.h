#ifndef LUNASVG_CSSVALUE_H
#define LUNASVG_CSSVALUE_H

#include "svgproperty.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lunasvg {

// An expression of calc(), min(), max() and the other functions of CSS that make a number.
class CssMath {
public:
    // The whole of the text is the expression, which begins with the name of a function.
    static std::shared_ptr<const CssMath> parse(std::string_view input);

    // With the lengths in the units that the function gives them.
    float evaluate(const std::function<float(const Length&)>& resolve) const;

    // The same expression with other lengths.
    std::shared_ptr<const CssMath> convert(const std::function<Length(const Length&)>& convertLength) const;

    // Its text with a single value, if it does not mix units.
    bool toString(std::string& output) const;

private:
    enum class Operator : uint8_t {
        Value, Add, Multiply, Divide, Min, Max, Clamp, Round, Modulo, Remainder, Absolute, Sign, Root, Power, Hypotenuse,
        Exponential, Logarithm, Sine, Cosine, Tangent, Arcsine, Arccosine, Arctangent, Arctangent2
    };

    enum class Kind : uint8_t { Length, Angle, Time };

    // A value with the power of its unit, so that the division of two lengths is a number.
    struct Quantity {
        double value = 0;
        int power = 0;
        Kind kind = Kind::Length;
    };

    struct Function;
    struct Parser;

    Quantity evaluateQuantity(const std::function<float(const Length&)>& resolve) const;
    const CssMath* firstUnit(bool& isMixed) const;

    Operator m_operator = Operator::Value;
    Kind m_kind = Kind::Length;
    int8_t m_rounding = 0; // to the nearest, or up, down and to zero
    Length m_length;
    std::vector<CssMath> m_operands;
};

// Changes the functions that can already be worked out into numbers.
void simplifyMath(std::string& value);

// Takes a color from the start of the input. The dark scheme only changes the colors of the system.
std::optional<Color> readCssColor(std::string_view& input, const std::optional<Color>& currentColor, bool isDark = false);

// Changes every light-dark() into one of its values.
void resolveSchemes(std::string& value, bool isDark);

// Where the parenthesis that is open at a position ends, or npos.
size_t closingParenthesis(std::string_view input, size_t open);

// A backslash and a character, or its number in hexadecimal and perhaps a space.
bool readCssEscape(std::string_view& input, std::string& output);

// What is between the quotes at the start of the input.
std::string readCssString(std::string_view& input);

bool equalsIgnoringCase(std::string_view input, std::string_view lowercase);

} // namespace lunasvg

#endif // LUNASVG_CSSVALUE_H
