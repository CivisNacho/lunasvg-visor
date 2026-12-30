#include "cssvalue.h"
#include "svgparserutils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace lunasvg {

constexpr double kPi = 3.14159265358979323846;

static char toLower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
}

bool equalsIgnoringCase(std::string_view input, std::string_view lowercase)
{
    return input.length() == lowercase.length() && std::equal(input.begin(), input.end(), lowercase.begin(), [](char a, char b) { return toLower(a) == b; });
}

size_t closingParenthesis(std::string_view input, size_t open)
{
    int depth = 0;
    char quote = 0;
    for(auto i = open; i < input.length(); ++i) {
        const auto c = input[i];
        if(quote) {
            if(c == quote)
                quote = 0;
        } else if(c == '"' || c == '\'') {
            quote = c;
        } else if(c == '(') {
            ++depth;
        } else if(c == ')' && --depth == 0) {
            return i;
        }
    }

    return std::string_view::npos;
}

static bool isNameChar(char c)
{
    return IS_ALPHA(c) || IS_NUM(c) || c == '-' || c == '_' || (c & 0x80);
}

struct CssMath::Function {
    std::string_view name;
    Operator op;
    size_t minCount;
    size_t maxCount;
};

struct CssMath::Parser {
    std::string_view input;
    int depth = 0;
    int count = 0;

    static const Function* findFunction(std::string_view name)
    {
        static const Function functions[] = {
            {"calc", Operator::Add, 1, 1}, {"-webkit-calc", Operator::Add, 1, 1}, {"min", Operator::Min, 1, 32}, {"max", Operator::Max, 1, 32},
            {"clamp", Operator::Clamp, 3, 3}, {"round", Operator::Round, 1, 3}, {"mod", Operator::Modulo, 2, 2}, {"rem", Operator::Remainder, 2, 2},
            {"abs", Operator::Absolute, 1, 1}, {"sign", Operator::Sign, 1, 1}, {"sqrt", Operator::Root, 1, 1}, {"pow", Operator::Power, 2, 2},
            {"hypot", Operator::Hypotenuse, 1, 32}, {"exp", Operator::Exponential, 1, 1}, {"log", Operator::Logarithm, 1, 2},
            {"sin", Operator::Sine, 1, 1}, {"cos", Operator::Cosine, 1, 1}, {"tan", Operator::Tangent, 1, 1}, {"asin", Operator::Arcsine, 1, 1},
            {"acos", Operator::Arccosine, 1, 1}, {"atan", Operator::Arctangent, 1, 1}, {"atan2", Operator::Arctangent2, 2, 2}
        };

        for(const auto& function : functions) {
            if(equalsIgnoringCase(name, function.name)) {
                return &function;
            }
        }

        return nullptr;
    }

    bool parseSum(CssMath& node)
    {
        // Files are not to be trusted: neither how deep they go nor how long they are.
        if(++depth > 32)
            return false;
        CssMath first;
        if(!parseProduct(first))
            return false;
        std::vector<CssMath> terms;
        terms.push_back(std::move(first));
        while(skipOptionalSpaces(input) && (input.front() == '+' || input.front() == '-')) {
            const auto isNegative = input.front() == '-';
            input.remove_prefix(1);
            CssMath term;
            if(!parseProduct(term))
                return false;
            if(isNegative) {
                CssMath product;
                product.m_operator = Operator::Multiply;
                product.m_operands.resize(1);
                product.m_operands[0].m_length = Length(-1.f, LengthUnits::None);
                product.m_operands.push_back(std::move(term));
                term = std::move(product);
            }

            terms.push_back(std::move(term));
        }

        --depth;
        if(terms.size() == 1) {
            node = std::move(terms.front());
        } else {
            node.m_operator = Operator::Add;
            node.m_operands = std::move(terms);
        }

        return true;
    }

    bool parseProduct(CssMath& node)
    {
        if(!parseValue(node))
            return false;
        while(skipOptionalSpaces(input) && (input.front() == '*' || input.front() == '/')) {
            CssMath product;
            product.m_operator = input.front() == '*' ? Operator::Multiply : Operator::Divide;
            input.remove_prefix(1);
            CssMath factor;
            if(!parseValue(factor))
                return false;
            product.m_operands.push_back(std::move(node));
            product.m_operands.push_back(std::move(factor));
            node = std::move(product);
        }

        return true;
    }

    bool parseValue(CssMath& node)
    {
        if(++count > 512 || !skipOptionalSpaces(input))
            return false;
        if(skipDelimiter(input, '('))
            return parseSum(node) && (skipOptionalSpaces(input), skipDelimiter(input, ')'));
        size_t length = 0;
        while(length < input.length() && isNameChar(input[length]))
            ++length;
        const auto name = input.substr(0, length);
        if(length < input.length() && input[length] == '(') {
            const auto function = findFunction(name);
            if(function == nullptr)
                return false;
            input.remove_prefix(length + 1);
            node.m_operator = function->op;
            if(function->op == Operator::Round) {
                static const std::string_view strategies[] = {"nearest", "up", "down", "to-zero"};
                skipOptionalSpaces(input);
                for(int i = 0; i < 4; ++i) {
                    if(skipString(input, strategies[i])) {
                        node.m_rounding = static_cast<int8_t>(i);
                        skipOptionalSpaces(input);
                        if(!skipDelimiter(input, ',')) {
                            return false;
                        }
                    }
                }
            }

            do {
                node.m_operands.emplace_back();
                if(node.m_operands.size() > function->maxCount || !parseSum(node.m_operands.back()))
                    return false;
                skipOptionalSpaces(input);
            } while(skipDelimiter(input, ','));
            return node.m_operands.size() >= function->minCount && skipDelimiter(input, ')');
        }

        static const std::pair<std::string_view, float> constants[] = {
            {"pi", static_cast<float>(kPi)}, {"e", 2.71828183f}, {"infinity", std::numeric_limits<float>::max()}, {"-infinity", -std::numeric_limits<float>::max()}, {"nan", 0.f}
        };

        for(const auto& [constant, value] : constants) {
            if(equalsIgnoringCase(name, constant)) {
                node.m_length = Length(value, LengthUnits::None);
                input.remove_prefix(length);
                return true;
            }
        }

        const auto start = input;
        float value = 0.f;
        if(!parseNumber(input, value))
            return false;
        length = 0;
        while(length < input.length() && (IS_ALPHA(input[length]) || input[length] == '%'))
            ++length;
        const auto unit = input.substr(0, length);
        input.remove_prefix(length);
        static const struct {
            std::string_view name;
            Kind kind;
            float scale;
        } units[] = {
            {"deg", Kind::Angle, 1.f}, {"rad", Kind::Angle, static_cast<float>(180. / kPi)}, {"grad", Kind::Angle, 0.9f}, {"turn", Kind::Angle, 360.f},
            {"s", Kind::Time, 1.f}, {"ms", Kind::Time, 0.001f}
        };

        for(const auto& entry : units) {
            if(equalsIgnoringCase(unit, entry.name)) {
                node.m_kind = entry.kind;
                node.m_length = Length(value * entry.scale, LengthUnits::Px);
                return true;
            }
        }

        return node.m_length.parse(start.substr(0, start.length() - input.length()), LengthNegativeMode::Allow);
    }
};

std::shared_ptr<const CssMath> CssMath::parse(std::string_view input)
{
    Parser parser{input};
    auto math = std::make_shared<CssMath>();
    if(!parser.parseValue(*math) || skipOptionalSpaces(parser.input))
        return nullptr;
    return math;
}

CssMath::Quantity CssMath::evaluateQuantity(const std::function<float(const Length&)>& resolve) const
{
    if(m_operator == Operator::Value) {
        if(m_kind != Kind::Length)
            return {m_length.value(), 1, m_kind};
        if(m_length.units() == LengthUnits::None)
            return {m_length.value(), 0, m_kind};
        return {resolve(m_length), 1, m_kind};
    }

    std::vector<Quantity> values;
    for(const auto& operand : m_operands)
        values.push_back(operand.evaluateQuantity(resolve));
    auto result = values.front();
    for(const auto& value : values) {
        if(value.power != 0 && result.power == 0) {
            result.kind = value.kind;
        }
    }

    auto radians = [](const Quantity& value) { return value.kind == Kind::Angle && value.power != 0 ? value.value * kPi / 180. : value.value; };
    auto finish = [](double value, int power, Kind kind) { return Quantity{std::isfinite(value) ? value : 0., power, kind}; };
    const auto a = values.front().value;
    const auto b = values.size() > 1 ? values[1].value : 1.;
    switch(m_operator) {
    case Operator::Add:
        for(size_t i = 1; i < values.size(); ++i) {
            result.value += values[i].value;
            result.power = std::max(result.power, values[i].power);
        }

        return result;
    case Operator::Multiply:
        return finish(a * b, values[0].power + values[1].power, result.kind);
    case Operator::Divide:
        return finish(b == 0. ? 0. : a / b, values[0].power - values[1].power, result.kind);
    case Operator::Min:
        for(const auto& value : values)
            result.value = std::min(result.value, value.value);
        return result;
    case Operator::Max:
        for(const auto& value : values)
            result.value = std::max(result.value, value.value);
        return result;
    case Operator::Clamp:
        return finish(std::max(a, std::min(b, values[2].value)), values[1].power, result.kind);
    case Operator::Round: {
        if(b == 0.)
            return result;
        const auto quotient = a / b;
        const auto rounded = m_rounding == 0 ? std::floor(quotient + 0.5) : m_rounding == 1 ? std::ceil(quotient) : m_rounding == 2 ? std::floor(quotient) : std::trunc(quotient);
        return finish(rounded * b, result.power, result.kind);
    }
    case Operator::Modulo:
        return finish(b == 0. ? 0. : a - b * std::floor(a / b), result.power, result.kind);
    case Operator::Remainder:
        return finish(b == 0. ? 0. : std::fmod(a, b), result.power, result.kind);
    case Operator::Absolute:
        return finish(std::abs(a), result.power, result.kind);
    case Operator::Sign:
        return finish(a > 0. ? 1. : a < 0. ? -1. : 0., 0, result.kind);
    case Operator::Root:
        return finish(std::sqrt(std::max(0., a)), 0, result.kind);
    case Operator::Power:
        return finish(std::pow(a, b), 0, result.kind);
    case Operator::Hypotenuse: {
        double sum = 0;
        for(const auto& value : values)
            sum += value.value * value.value;
        return finish(std::sqrt(sum), result.power, result.kind);
    }
    case Operator::Exponential:
        return finish(std::exp(a), 0, result.kind);
    case Operator::Logarithm:
        return finish(values.size() > 1 ? std::log(a) / std::log(b) : std::log(a), 0, result.kind);
    case Operator::Sine:
        return finish(std::sin(radians(values[0])), 0, result.kind);
    case Operator::Cosine:
        return finish(std::cos(radians(values[0])), 0, result.kind);
    case Operator::Tangent:
        return finish(std::tan(radians(values[0])), 0, result.kind);
    case Operator::Arcsine:
        return finish(std::asin(std::clamp(a, -1., 1.)) * 180. / kPi, 1, Kind::Angle);
    case Operator::Arccosine:
        return finish(std::acos(std::clamp(a, -1., 1.)) * 180. / kPi, 1, Kind::Angle);
    case Operator::Arctangent:
        return finish(std::atan(a) * 180. / kPi, 1, Kind::Angle);
    case Operator::Arctangent2:
        return finish(std::atan2(a, b) * 180. / kPi, 1, Kind::Angle);
    default:
        return result;
    }
}

float CssMath::evaluate(const std::function<float(const Length&)>& resolve) const
{
    constexpr double kMax = 1e30;
    return static_cast<float>(std::clamp(evaluateQuantity(resolve).value, -kMax, kMax));
}

std::shared_ptr<const CssMath> CssMath::convert(const std::function<Length(const Length&)>& convertLength) const
{
    auto math = std::make_shared<CssMath>(*this);
    std::function<void(CssMath&)> visit = [&](CssMath& node) {
        if(node.m_operator == Operator::Value && node.m_kind == Kind::Length && node.m_length.units() != LengthUnits::None)
            node.m_length = convertLength(node.m_length);
        for(auto& operand : node.m_operands) {
            visit(operand);
        }
    };

    visit(*math);
    return math;
}

const CssMath* CssMath::firstUnit(bool& isMixed) const
{
    if(m_operator == Operator::Value)
        return m_length.units() == LengthUnits::None ? nullptr : this;
    // The angles inside a trigonometric function are not those of its result.
    const auto isNumber = m_operator >= Operator::Sine && m_operator <= Operator::Tangent;
    const CssMath* first = nullptr;
    for(const auto& operand : m_operands) {
        const auto unit = operand.firstUnit(isMixed);
        if(unit == nullptr)
            continue;
        if(isNumber)
            isMixed |= unit->m_kind != Kind::Angle;
        else if(first == nullptr)
            first = unit;
        else if(first->m_kind != unit->m_kind || first->m_length.units() != unit->m_length.units()) {
            isMixed = true;
        }
    }

    return first;
}

bool CssMath::toString(std::string& output) const
{
    static const std::pair<LengthUnits, const char*> names[] = {
        {LengthUnits::Percent, "%"}, {LengthUnits::Px, "px"}, {LengthUnits::Em, "em"}, {LengthUnits::Ex, "ex"}, {LengthUnits::Ch, "ch"}, {LengthUnits::Rem, "rem"},
        {LengthUnits::Lh, "lh"}, {LengthUnits::Rlh, "rlh"}, {LengthUnits::Rex, "rex"}, {LengthUnits::Rch, "rch"}, {LengthUnits::Vw, "vw"},
        {LengthUnits::Vh, "vh"}, {LengthUnits::Vmin, "vmin"}, {LengthUnits::Vmax, "vmax"}
    };

    auto isMixed = false;
    const auto unit = firstUnit(isMixed);
    if(isMixed)
        return false;
    const auto quantity = evaluateQuantity([](const Length& length) { return length.value(); });
    if(!std::isfinite(quantity.value) || quantity.power < 0 || quantity.power > 1)
        return false;
    char buffer[64];
    snprintf(buffer, sizeof(buffer), "%.8g", std::abs(quantity.value) < 1e-9 ? 0. : quantity.value);
    output = buffer;
    if(quantity.power == 0)
        return true;
    if(quantity.kind != Kind::Length) {
        output += quantity.kind == Kind::Angle ? "deg" : "s";
        return true;
    }

    for(const auto& [units, name] : names) {
        if(unit && unit->m_length.units() == units) {
            output += name;
            return true;
        }
    }

    return false;
}

void simplifyMath(std::string& value)
{
    for(size_t i = value.find('('); i != std::string::npos; i = value.find('(', i + 1)) {
        auto start = i;
        while(start > 0 && isNameChar(value[start - 1]))
            --start;
        const auto name = std::string_view(value).substr(start, i - start);
        const auto isEnvironment = equalsIgnoringCase(name, "env");
        if(name.empty() || (CssMath::parse(std::string(name) + "(1,1,1)") == nullptr && CssMath::parse(std::string(name) + "(1)") == nullptr && CssMath::parse(std::string(name) + "(1,1)") == nullptr && !isEnvironment))
            continue;
        const auto end = closingParenthesis(value, i);
        if(end == std::string::npos)
            return;
        std::string text;
        if(isEnvironment) {
            // There is nothing around the drawing.
            const auto comma = value.find(',', i);
            text = comma < end ? value.substr(comma + 1, end - comma - 1) : "0px";
        } else {
            const auto math = CssMath::parse(std::string_view(value).substr(start, end + 1 - start));
            if(math == nullptr || !math->toString(text)) {
                i = end;
                continue;
            }
        }

        value.replace(start, end + 1 - start, text);
        i = start;
    }
}

using Channels = std::array<double, 3>;
using Matrix3 = std::array<double, 9>;

// Of a color, without rounding or limits.
struct ColorValue {
    Channels channels = {};
    double alpha = 1;
};

static Channels multiply(const Matrix3& m, const Channels& c)
{
    return {m[0] * c[0] + m[1] * c[1] + m[2] * c[2], m[3] * c[0] + m[4] * c[1] + m[5] * c[2], m[6] * c[0] + m[7] * c[1] + m[8] * c[2]};
}

static Matrix3 inverse(const Matrix3& m)
{
    const auto a = m[4] * m[8] - m[5] * m[7];
    const auto b = m[5] * m[6] - m[3] * m[8];
    const auto c = m[3] * m[7] - m[4] * m[6];
    const auto d = 1. / (m[0] * a + m[1] * b + m[2] * c);
    return {a * d, (m[2] * m[7] - m[1] * m[8]) * d, (m[1] * m[5] - m[2] * m[4]) * d,
            b * d, (m[0] * m[8] - m[2] * m[6]) * d, (m[2] * m[3] - m[0] * m[5]) * d,
            c * d, (m[1] * m[6] - m[0] * m[7]) * d, (m[0] * m[4] - m[1] * m[3]) * d};
}

static double signedPower(double value, double power)
{
    return value < 0 ? -std::pow(-value, power) : std::pow(value, power);
}

enum class ColorSpace : uint8_t { Rgb, Hsl, Hwb, Lab, Lch, Oklab, Oklch, Srgb, SrgbLinear, DisplayP3, A98, Prophoto, Rec2020, XyzD50, XyzD65 };

static double decodeChannel(ColorSpace space, double value)
{
    const auto absolute = std::abs(value);
    switch(space) {
    case ColorSpace::Srgb:
    case ColorSpace::DisplayP3:
        return absolute <= 0.04045 ? value / 12.92 : signedPower((absolute + 0.055) / 1.055, 2.4) * (value < 0 ? -1 : 1);
    case ColorSpace::A98:
        return signedPower(value, 563. / 256.);
    case ColorSpace::Prophoto:
        return absolute <= 16. / 512. ? value / 16. : signedPower(value, 1.8);
    case ColorSpace::Rec2020:
        return absolute < 0.08124285829863151 ? value / 4.5 : signedPower((absolute + 0.09929682680944) / 1.09929682680944, 1. / 0.45) * (value < 0 ? -1 : 1);
    default:
        return value;
    }
}

static double encodeChannel(ColorSpace space, double value)
{
    const auto absolute = std::abs(value);
    const auto sign = value < 0 ? -1. : 1.;
    switch(space) {
    case ColorSpace::Srgb:
    case ColorSpace::DisplayP3:
        return absolute <= 0.0031308 ? value * 12.92 : sign * (1.055 * std::pow(absolute, 1. / 2.4) - 0.055);
    case ColorSpace::A98:
        return signedPower(value, 256. / 563.);
    case ColorSpace::Prophoto:
        return absolute < 1. / 512. ? value * 16. : signedPower(value, 1. / 1.8);
    case ColorSpace::Rec2020:
        return absolute < 0.018053968510807 ? value * 4.5 : sign * (1.09929682680944 * std::pow(absolute, 0.45) - 0.09929682680944);
    default:
        return value;
    }
}

// From the linear channels of a space to XYZ with the white of D65, or with that of D50 for the ones that use it.
static const Matrix3& matrixToXyz(ColorSpace space)
{
    static const Matrix3 srgb = {0.4123907992659595, 0.357584339383878, 0.1804807884018343, 0.21263900587151036, 0.715168678767756, 0.07219231536073371, 0.01933081871559185, 0.11919477979462599, 0.9505321522496606};
    static const Matrix3 p3 = {0.4865709486482162, 0.26566769316909306, 0.1982172852343625, 0.2289745640697488, 0.6917385218365064, 0.079286914093745, 0., 0.04511338185890264, 1.043944368900976};
    static const Matrix3 a98 = {0.5766690429101305, 0.1855582379065463, 0.1882286462349947, 0.29734497525053605, 0.6273635662554661, 0.07529145849399788, 0.02703136138641234, 0.07068885253582723, 0.9913375368376388};
    static const Matrix3 prophoto = {0.7977666449006423, 0.13518129740053308, 0.0313477341283922, 0.2880748288194013, 0.711835234241873, 0.00008993693872564, 0., 0., 0.8251046025104602};
    static const Matrix3 rec2020 = {0.6369580483012914, 0.14461690358620832, 0.1688809751641721, 0.2627002120112671, 0.6779980715188708, 0.05930171646986196, 0., 0.028072693049087428, 1.060985057710791};
    switch(space) {
    case ColorSpace::DisplayP3: return p3;
    case ColorSpace::A98: return a98;
    case ColorSpace::Prophoto: return prophoto;
    case ColorSpace::Rec2020: return rec2020;
    default: return srgb;
    }
}

static const Matrix3& whiteFromD50()
{
    static const Matrix3 matrix = {0.955473421488075, -0.02309845494876471, 0.06325924320057072, -0.0283697093338637, 1.0099953980813041, 0.021041441191917323, 0.012314014864481998, -0.020507649298898964, 1.330365926242124};
    return matrix;
}

static double wrapHue(double hue)
{
    hue = std::fmod(hue, 360.);
    return hue < 0 ? hue + 360. : hue;
}

static Channels hslToRgb(double hue, double saturation, double lightness)
{
    auto channel = [&](double n) {
        const auto k = std::fmod(n + wrapHue(hue) / 30., 12.);
        const auto a = saturation * std::min(lightness, 1. - lightness);
        return lightness - a * std::max(-1., std::min({k - 3., 9. - k, 1.}));
    };

    return {channel(0), channel(8), channel(4)};
}

static Channels toPolar(const Channels& lab)
{
    const auto chroma = std::hypot(lab[1], lab[2]);
    return {lab[0], chroma, chroma < 1e-5 ? 0. : wrapHue(std::atan2(lab[2], lab[1]) * 180. / kPi)};
}

static Channels fromPolar(const Channels& lch)
{
    const auto angle = lch[2] * kPi / 180.;
    return {lch[0], lch[1] * std::cos(angle), lch[1] * std::sin(angle)};
}

static const Matrix3 kXyzToLms = {0.8190224379967030, 0.3619062600528904, -0.1288737815209879, 0.0329836539323885, 0.9292868615863434, 0.0361446663506424, 0.0481771893596242, 0.2642395317527308, 0.6335478284694309};
static const Matrix3 kLmsToOklab = {0.2104542683093140, 0.7936177747023054, -0.0040720430116193, 1.9779985324311684, -2.4285922420485799, 0.4505937096174110, 0.0259040424655478, 0.7827717124575296, -0.8086757549230774};

static Channels toXyz(ColorSpace space, const Channels& c)
{
    switch(space) {
    case ColorSpace::Rgb:
        return toXyz(ColorSpace::Srgb, {c[0] / 255., c[1] / 255., c[2] / 255.});
    case ColorSpace::Hsl:
        return toXyz(ColorSpace::Srgb, hslToRgb(c[0], std::max(0., c[1]) / 100., c[2] / 100.));
    case ColorSpace::Hwb: {
        const auto white = c[1] / 100., black = c[2] / 100.;
        if(white + black >= 1.)
            return toXyz(ColorSpace::Srgb, {white / (white + black), white / (white + black), white / (white + black)});
        auto rgb = hslToRgb(c[0], 1., 0.5);
        for(auto& channel : rgb)
            channel = channel * (1. - white - black) + white;
        return toXyz(ColorSpace::Srgb, rgb);
    }
    case ColorSpace::Lch:
        return toXyz(ColorSpace::Lab, fromPolar(c));
    case ColorSpace::Oklch:
        return toXyz(ColorSpace::Oklab, fromPolar(c));
    case ColorSpace::Lab: {
        constexpr double kappa = 24389. / 27., epsilon = 216. / 24389.;
        const auto fy = (c[0] + 16.) / 116., fx = c[1] / 500. + fy, fz = fy - c[2] / 200.;
        auto unpack = [&](double f) { return f * f * f > epsilon ? f * f * f : (116. * f - 16.) / kappa; };
        return multiply(whiteFromD50(), {unpack(fx) * 0.3457 / 0.3585, c[0] > kappa * epsilon ? fy * fy * fy : c[0] / kappa, unpack(fz) * (1. - 0.3457 - 0.3585) / 0.3585});
    }
    case ColorSpace::Oklab: {
        static const auto toLms = inverse(kLmsToOklab), toXyz = inverse(kXyzToLms);
        auto lms = multiply(toLms, c);
        for(auto& channel : lms)
            channel = channel * channel * channel;
        return multiply(toXyz, lms);
    }
    case ColorSpace::XyzD65:
        return c;
    case ColorSpace::XyzD50:
        return multiply(whiteFromD50(), c);
    default: {
        const auto xyz = multiply(matrixToXyz(space), {decodeChannel(space, c[0]), decodeChannel(space, c[1]), decodeChannel(space, c[2])});
        return space == ColorSpace::Prophoto ? multiply(whiteFromD50(), xyz) : xyz;
    }
    }
}

static Channels fromXyz(ColorSpace space, const Channels& xyz)
{
    static const auto toD50 = inverse(whiteFromD50());
    switch(space) {
    case ColorSpace::Rgb: {
        auto c = fromXyz(ColorSpace::Srgb, xyz);
        for(auto& channel : c)
            channel *= 255.;
        return c;
    }
    case ColorSpace::Hsl:
    case ColorSpace::Hwb: {
        const auto c = fromXyz(ColorSpace::Srgb, xyz);
        const auto top = std::max({c[0], c[1], c[2]}), bottom = std::min({c[0], c[1], c[2]}), range = top - bottom;
        auto hue = 0.;
        if(range > 1e-7)
            hue = 60. * (top == c[0] ? (c[1] - c[2]) / range + (c[1] < c[2] ? 6. : 0.) : top == c[1] ? (c[2] - c[0]) / range + 2. : (c[0] - c[1]) / range + 4.);
        if(space == ColorSpace::Hwb)
            return {hue, bottom * 100., (1. - top) * 100.};
        const auto lightness = (top + bottom) / 2.;
        const auto divisor = 1. - std::abs(2. * lightness - 1.);
        return {hue, range > 1e-7 && std::abs(divisor) > 1e-9 ? range / divisor * 100. : 0., lightness * 100.};
    }
    case ColorSpace::Lch:
        return toPolar(fromXyz(ColorSpace::Lab, xyz));
    case ColorSpace::Oklch:
        return toPolar(fromXyz(ColorSpace::Oklab, xyz));
    case ColorSpace::Lab: {
        constexpr double kappa = 24389. / 27., epsilon = 216. / 24389.;
        const auto c = multiply(toD50, xyz);
        auto pack = [&](double value) { return value > epsilon ? std::cbrt(value) : (kappa * value + 16.) / 116.; };
        const auto x = pack(c[0] * 0.3585 / 0.3457), y = pack(c[1]), z = pack(c[2] * 0.3585 / (1. - 0.3457 - 0.3585));
        return {116. * y - 16., 500. * (x - y), 200. * (y - z)};
    }
    case ColorSpace::Oklab: {
        auto lms = multiply(kXyzToLms, xyz);
        for(auto& channel : lms)
            channel = std::cbrt(channel);
        return multiply(kLmsToOklab, lms);
    }
    case ColorSpace::XyzD65:
        return xyz;
    case ColorSpace::XyzD50:
        return multiply(toD50, xyz);
    default: {
        auto c = multiply(inverse(matrixToXyz(space)), space == ColorSpace::Prophoto ? multiply(toD50, xyz) : xyz);
        for(auto& channel : c)
            channel = encodeChannel(space, channel);
        return c;
    }
    }
}

static const struct {
    std::string_view name;
    ColorSpace space;
    char channels[4];
    double percents[3]; // what a hundred percent is
} kColorFunctions[] = {
    {"rgb", ColorSpace::Rgb, "rgb", {255., 255., 255.}}, {"rgba", ColorSpace::Rgb, "rgb", {255., 255., 255.}},
    {"hsl", ColorSpace::Hsl, "hsl", {360., 100., 100.}}, {"hsla", ColorSpace::Hsl, "hsl", {360., 100., 100.}},
    {"hwb", ColorSpace::Hwb, "hwb", {360., 100., 100.}}, {"lab", ColorSpace::Lab, "lab", {100., 125., 125.}},
    {"lch", ColorSpace::Lch, "lch", {100., 150., 360.}}, {"oklab", ColorSpace::Oklab, "lab", {1., 0.4, 0.4}}, {"oklch", ColorSpace::Oklch, "lch", {1., 0.4, 360.}},
    {"srgb", ColorSpace::Srgb, "rgb", {1., 1., 1.}}, {"srgb-linear", ColorSpace::SrgbLinear, "rgb", {1., 1., 1.}}, {"display-p3", ColorSpace::DisplayP3, "rgb", {1., 1., 1.}},
    {"a98-rgb", ColorSpace::A98, "rgb", {1., 1., 1.}}, {"prophoto-rgb", ColorSpace::Prophoto, "rgb", {1., 1., 1.}}, {"rec2020", ColorSpace::Rec2020, "rgb", {1., 1., 1.}},
    {"xyz", ColorSpace::XyzD65, "xyz", {1., 1., 1.}}, {"xyz-d65", ColorSpace::XyzD65, "xyz", {1., 1., 1.}}, {"xyz-d50", ColorSpace::XyzD50, "xyz", {1., 1., 1.}}
};

static int hueIndex(ColorSpace space)
{
    return space == ColorSpace::Hsl || space == ColorSpace::Hwb ? 0 : space == ColorSpace::Lch || space == ColorSpace::Oklch ? 2 : -1;
}

// The words between spaces, commas and slashes, which are also words. What is inside parentheses is not split.
static std::vector<std::string_view> splitWords(std::string_view input)
{
    std::vector<std::string_view> words;
    int depth = 0;
    size_t start = 0;
    for(size_t i = 0; i <= input.length(); ++i) {
        const auto c = i < input.length() ? input[i] : ' ';
        if(depth == 0 && (IS_WS(c) || c == ',' || c == '/')) {
            if(i > start)
                words.push_back(input.substr(start, i - start));
            if(c == '/' || c == ',')
                words.push_back(input.substr(i, 1));
            start = i + 1;
        } else if(c == '(') {
            ++depth;
        } else if(c == ')') {
            --depth;
        }
    }

    return words;
}

// A channel: a number, a percentage, an angle or an expression with the channels of another color.
static bool parseChannel(std::string_view word, double percent, const std::vector<std::pair<std::string_view, double>>& names, double& output)
{
    if(equalsIgnoringCase(word, "none")) {
        output = 0.;
        return true;
    }

    std::string text;
    for(size_t i = 0; i < word.length();) {
        auto end = i;
        while(end < word.length() && isNameChar(word[end]))
            ++end;
        const auto name = word.substr(i, end - i);
        auto isFound = false;
        for(const auto& [channel, value] : names) {
            if(name == channel) {
                char buffer[40];
                snprintf(buffer, sizeof(buffer), "%.9g", value);
                text += buffer;
                isFound = true;
                break;
            }
        }

        if(!isFound)
            text += name;
        if(end == i)
            text += word[end++];
        i = end;
    }

    simplifyMath(text);
    std::string_view input(text);
    if(!parseNumber(input, output))
        return false;
    if(input == "%")
        output *= percent / 100.;
    else if(input == "rad")
        output *= 180. / kPi;
    else if(input == "grad")
        output *= 0.9;
    else if(input == "turn")
        output *= 360.;
    else if(!input.empty() && input != "deg")
        return false;
    return true;
}

static std::optional<ColorValue> readColorValue(std::string_view& input, const std::optional<Color>& currentColor, bool isDark, int depth);

// The arguments of rgb(), oklch(), color() and the others.
static std::optional<ColorValue> parseColorFunction(std::string_view name, std::string_view arguments, const std::optional<Color>& currentColor, bool isDark, int depth)
{
    auto words = splitWords(arguments);
    std::optional<ColorValue> source;
    if(words.size() > 1 && equalsIgnoringCase(words[0], "from")) {
        auto text = words[1];
        source = readColorValue(text, currentColor, isDark, depth + 1);
        if(!source || !text.empty())
            return std::nullopt;
        words.erase(words.begin(), words.begin() + 2);
    }

    if(equalsIgnoringCase(name, "color")) {
        if(words.empty())
            return std::nullopt;
        name = words.front();
        words.erase(words.begin());
    } else if(name.length() > 5) {
        return std::nullopt; // the name of a space is not that of a function
    }

    for(const auto& function : kColorFunctions) {
        if(!equalsIgnoringCase(name, function.name))
            continue;
        std::vector<std::pair<std::string_view, double>> names;
        ColorValue result;
        if(source) {
            const auto channels = fromXyz(function.space, source->channels);
            for(int i = 0; i < 3; ++i)
                names.emplace_back(std::string_view(function.channels + i, 1), channels[i]);
            names.emplace_back("alpha", source->alpha);
            result.alpha = source->alpha;
        }

        words.erase(std::remove_if(words.begin(), words.end(), [](auto word) { return word == "," || word == "/"; }), words.end());
        if(words.size() < 3 || words.size() > 4)
            return std::nullopt;
        for(int i = 0; i < 3; ++i) {
            if(!parseChannel(words[i], function.percents[i], names, result.channels[i])) {
                return std::nullopt;
            }
        }

        if(words.size() == 4 && !parseChannel(words[3], 1., names, result.alpha))
            return std::nullopt;
        if(function.space == ColorSpace::Lab || function.space == ColorSpace::Lch || function.space == ColorSpace::Oklab || function.space == ColorSpace::Oklch)
            result.channels[0] = std::clamp(result.channels[0], 0., function.percents[0]);
        result.alpha = std::clamp(result.alpha, 0., 1.);
        result.channels = toXyz(function.space, result.channels);
        return result;
    }

    return std::nullopt;
}

// color-mix(in space, a 30%, b)
static std::optional<ColorValue> parseColorMix(std::string_view arguments, const std::optional<Color>& currentColor, bool isDark, int depth)
{
    std::vector<std::vector<std::string_view>> parts(1);
    for(auto word : splitWords(arguments)) {
        if(word == ",")
            parts.emplace_back();
        else {
            parts.back().push_back(word);
        }
    }

    auto space = ColorSpace::Oklab;
    std::string_view path("shorter");
    if(!parts.empty() && !parts[0].empty() && equalsIgnoringCase(parts[0][0], "in")) {
        if(parts[0].size() < 2)
            return std::nullopt;
        auto isFound = false;
        for(const auto& function : kColorFunctions) {
            if(equalsIgnoringCase(parts[0][1], function.name)) {
                space = function.space;
                isFound = true;
            }
        }

        if(!isFound)
            return std::nullopt;
        if(parts[0].size() > 2)
            path = parts[0][2];
        parts.erase(parts.begin());
    }

    if(parts.size() != 2)
        return std::nullopt;
    ColorValue colors[2];
    double amounts[2] = {-1., -1.};
    for(int i = 0; i < 2; ++i) {
        for(auto word : parts[i]) {
            auto rest = word;
            double value = 0.;
            if(parseNumber(rest, value) && rest == "%") {
                amounts[i] = std::clamp(value, 0., 100.);
                continue;
            }

            std::string expression(word);
            simplifyMath(expression);
            rest = expression;
            if(parseNumber(rest, value) && rest == "%") {
                amounts[i] = std::clamp(value, 0., 100.);
                continue;
            }

            const auto color = readColorValue(word, currentColor, isDark, depth + 1);
            if(!color || !word.empty())
                return std::nullopt;
            colors[i] = *color;
        }
    }

    if(amounts[0] < 0. && amounts[1] < 0.)
        amounts[0] = amounts[1] = 50.;
    else if(amounts[0] < 0.)
        amounts[0] = 100. - amounts[1];
    else if(amounts[1] < 0.)
        amounts[1] = 100. - amounts[0];
    const auto sum = amounts[0] + amounts[1];
    if(sum <= 0.)
        return std::nullopt;
    const auto weight = amounts[1] / sum;
    auto first = fromXyz(space, colors[0].channels);
    auto second = fromXyz(space, colors[1].channels);
    const auto hue = hueIndex(space);
    if(hue >= 0) {
        // The hue of a gray is that of the other color.
        const auto isPolar = hue == 2;
        auto isGray = [&](const Channels& c) { return isPolar ? c[1] < (space == ColorSpace::Oklch ? 4e-4 : 0.15) : space == ColorSpace::Hsl ? c[1] < 0.01 : c[1] + c[2] > 99.99; };
        if(isGray(first))
            first[hue] = second[hue];
        else if(isGray(second))
            second[hue] = first[hue];
        const auto difference = second[hue] - first[hue];
        if(path == "longer")
            second[hue] += difference > 0. && difference < 180. ? -360. : difference > -180. && difference <= 0. ? 360. : 0.;
        else if(path == "increasing")
            second[hue] += difference < 0. ? 360. : 0.;
        else if(path == "decreasing")
            second[hue] -= difference > 0. ? 360. : 0.;
        else
            second[hue] += difference > 180. ? -360. : difference < -180. ? 360. : 0.;
    }

    ColorValue result;
    result.alpha = colors[0].alpha * (1. - weight) + colors[1].alpha * weight;
    for(int i = 0; i < 3; ++i) {
        if(i == hue || result.alpha <= 0.)
            result.channels[i] = first[i] * (1. - weight) + second[i] * weight;
        else {
            result.channels[i] = (first[i] * colors[0].alpha * (1. - weight) + second[i] * colors[1].alpha * weight) / result.alpha;
        }
    }

    result.channels = toXyz(space, result.channels);
    result.alpha *= std::min(1., sum / 100.);
    return result;
}

static ColorValue fromColor(const Color& color)
{
    return {toXyz(ColorSpace::Srgb, {color.redF(), color.greenF(), color.blueF()}), color.alphaF()};
}

static Color toColor(const ColorValue& value)
{
    const auto rgb = fromXyz(ColorSpace::Srgb, value.channels);
    auto byte = [](double channel) { return static_cast<int>(std::clamp(channel, 0., 1.) * 255. + 0.5); };
    return Color(byte(rgb[0]), byte(rgb[1]), byte(rgb[2]), byte(value.alpha));
}

static std::optional<Color> readPlainColor(std::string_view& input, bool isDark)
{
    static const struct {
        std::string_view name;
        uint32_t light;
        uint32_t dark;
    } systemColors[] = {
        {"accentcolor", 0xFF0075FF, 0xFF99C8FF}, {"accentcolortext", 0xFFFFFFFF, 0xFF000000}, {"activetext", 0xFFFF0000, 0xFFFF9E9E}, {"buttonborder", 0xFF000000, 0xFFFFFFFF},
        {"buttonface", 0xFFEFEFEF, 0xFF6B6B6B}, {"buttontext", 0xFF000000, 0xFFFFFFFF}, {"canvas", 0xFFFFFFFF, 0xFF121212}, {"canvastext", 0xFF000000, 0xFFFFFFFF},
        {"field", 0xFFFFFFFF, 0xFF3B3B3B}, {"fieldtext", 0xFF000000, 0xFFFFFFFF}, {"graytext", 0xFF808080, 0xFF808080}, {"highlight", 0xFFB5D5FF, 0xFF3F638B},
        {"highlighttext", 0xFF000000, 0xFFFFFFFF}, {"linktext", 0xFF0000EE, 0xFF9E9EFF}, {"mark", 0xFFFFFF00, 0xFFFFFF00}, {"marktext", 0xFF000000, 0xFF000000}, {"visitedtext", 0xFF551A8B, 0xFFD0ADF0}
    };

    size_t length = 0;
    while(length < input.length() && IS_ALPHA(input[length]))
        ++length;
    for(const auto& color : systemColors) {
        if(equalsIgnoringCase(input.substr(0, length), color.name)) {
            input.remove_prefix(length);
            return Color(isDark ? color.dark : color.light);
        }
    }

    plutovg_color_t color;
    const auto count = plutovg_color_parse(&color, input.data(), static_cast<int>(input.length()));
    if(count == 0)
        return std::nullopt;
    input.remove_prefix(count);
    return Color(plutovg_color_to_argb32(&color));
}

static std::optional<ColorValue> readColorValue(std::string_view& input, const std::optional<Color>& currentColor, bool isDark, int depth)
{
    constexpr int kMaxDepth = 16;
    if(depth > kMaxDepth)
        return std::nullopt;
    size_t length = 0;
    while(length < input.length() && isNameChar(input[length]))
        ++length;
    const auto name = input.substr(0, length);
    if(equalsIgnoringCase(name, "currentcolor")) {
        if(!currentColor)
            return std::nullopt;
        input.remove_prefix(length);
        return fromColor(*currentColor);
    }

    if(length < input.length() && input[length] == '(') {
        const auto end = closingParenthesis(input, length);
        if(end == std::string_view::npos)
            return std::nullopt;
        const auto arguments = input.substr(length + 1, end - length - 1);
        const auto value = equalsIgnoringCase(name, "color-mix") ? parseColorMix(arguments, currentColor, isDark, depth) : parseColorFunction(name, arguments, currentColor, isDark, depth);
        if(value)
            input.remove_prefix(end + 1);
        return value;
    }

    if(const auto color = readPlainColor(input, isDark))
        return fromColor(*color);
    return std::nullopt;
}

std::optional<Color> readCssColor(std::string_view& input, const std::optional<Color>& currentColor, bool isDark)
{
    if(input.length() >= 12 && equalsIgnoringCase(input.substr(0, 12), "currentcolor")) {
        if(currentColor)
            input.remove_prefix(12);
        return currentColor;
    }

    if(const auto color = readPlainColor(input, isDark))
        return color;
    if(const auto value = readColorValue(input, currentColor, isDark, 0))
        return toColor(*value);
    return std::nullopt;
}

void resolveSchemes(std::string& value, bool isDark)
{
    for(size_t start; (start = value.rfind("light-dark(")) != std::string::npos;) { // the last one has no other inside
        const auto end = closingParenthesis(value, start + 10);
        if(end == std::string::npos)
            return;
        const auto arguments = std::string_view(value).substr(start + 11, end - start - 11);
        size_t comma = 0;
        for(int depth = 0; comma < arguments.length() && (depth > 0 || arguments[comma] != ','); ++comma)
            depth += arguments[comma] == '(' ? 1 : arguments[comma] == ')' ? -1 : 0;
        if(comma == arguments.length())
            return;
        auto part = isDark ? arguments.substr(comma + 1) : arguments.substr(0, comma);
        stripLeadingAndTrailingSpaces(part);
        value.replace(start, end + 1 - start, std::string(part));
    }
}

bool readCssEscape(std::string_view& input, std::string& output)
{
    input.remove_prefix(1);
    if(input.empty() || input.front() == '\n')
        return false;
    uint32_t character = 0;
    int count = 0;
    while(count < 6 && !input.empty() && isIntegralDigit(input.front(), 16)) {
        character = character * 16 + toIntegralDigit(input.front());
        input.remove_prefix(1);
        ++count;
    }

    if(count == 0) {
        output.push_back(input.front());
        input.remove_prefix(1);
        return true;
    }

    if(!input.empty() && IS_WS(input.front()))
        input.remove_prefix(1);
    if(character == 0 || character > 0x10FFFF || (character >= 0xD800 && character < 0xE000))
        character = 0xFFFD;
    if(character < 0x80) {
        output.push_back(static_cast<char>(character));
        return true;
    }

    const auto length = character < 0x800 ? 2 : character < 0x10000 ? 3 : 4;
    output.push_back(static_cast<char>((0xF00 >> length) | (character >> (6 * (length - 1)))));
    for(auto i = length - 2; i >= 0; --i)
        output.push_back(static_cast<char>(0x80 | ((character >> (6 * i)) & 0x3F)));
    return true;
}

std::string readCssString(std::string_view& input)
{
    std::string output;
    const auto quote = input.front();
    input.remove_prefix(1);
    while(!input.empty() && input.front() != quote) {
        if(input.front() != '\\') {
            output.push_back(input.front());
            input.remove_prefix(1);
        } else if(!readCssEscape(input, output) && !input.empty()) {
            input.remove_prefix(1); // the text goes on in the next line
        }
    }

    if(!input.empty())
        input.remove_prefix(1);
    return output;
}

} // namespace lunasvg
