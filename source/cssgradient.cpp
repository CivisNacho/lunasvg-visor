#include "cssgradient.h"
#include "cssvalue.h"
#include "htmlelement.h"
#include "svgparserutils.h"

#include <algorithm>
#include <cmath>

namespace lunasvg {

namespace {

constexpr float kPi = 3.14159265358979f;

struct Stop {
    std::optional<float> offset;
    Color color;
};

std::optional<float> parseAngle(std::string_view word)
{
    SVGAngle angle(PropertyID::Unknown);
    if(word.empty() || word.back() == '%' || !angle.parse(word))
        return std::nullopt;
    return angle.value();
}

// Mixes two colors with their opacity in them, as CSS does. The result keeps it.
uint32_t mixColors(const Color& a, const Color& b, float t, float opacity)
{
    const auto alpha = a.alphaF() + (b.alphaF() - a.alphaF()) * t;
    auto part = [&](float from, float to) { return static_cast<uint32_t>(std::clamp((from * a.alphaF() * (1.f - t) + to * b.alphaF() * t) * opacity, 0.f, 1.f) * 255.f + 0.5f); };
    return static_cast<uint32_t>(alpha * opacity * 255.f + 0.5f) << 24 | part(a.redF(), b.redF()) << 16 | part(a.greenF(), b.greenF()) << 8 | part(a.blueF(), b.blueF());
}

// The colors with their places, from 0 to 1. The length is that of the line of a linear gradient.
bool parseStops(const std::vector<std::string_view>& parts, size_t first, bool isConic, float length, const SVGElement* element, const Color& currentColor, std::vector<Stop>& stops)
{
    LengthContext lengthContext(element);
    for(auto i = first; i < parts.size(); ++i) {
        auto rest = parts[i];
        const auto color = readCssColor(rest, currentColor);
        if(!color)
            return false;
        Stop stop = {std::nullopt, *color};
        const auto places = splitCss(rest);
        for(auto word : places) {
            Length place;
            if(const auto angle = parseAngle(word); isConic && angle)
                stop.offset = *angle / 360.f;
            else if(!place.parse(word, LengthNegativeMode::Allow))
                return false;
            else if(place.units() == LengthUnits::Percent)
                stop.offset = place.value() / 100.f;
            else
                stop.offset = lengthContext.valueForLength(place, LengthDirection::Diagonal) / length;
            stops.push_back(stop);
        }

        if(places.empty()) {
            stops.push_back(stop);
        }
    }

    if(stops.empty())
        return false;
    // Each one is not before the last one, and the ones without a place are spread between the others.
    stops.front().offset = stops.front().offset.value_or(0.f);
    if(!stops.back().offset)
        stops.back().offset = 1.f;
    auto last = *stops.front().offset;
    for(size_t i = 1; i < stops.size(); ++i) {
        if(stops[i].offset) {
            last = std::max(last, *stops[i].offset);
        } else {
            auto next = i;
            while(!stops[next].offset)
                ++next;
            last += std::max(0.f, *stops[next].offset - last) / static_cast<float>(next - i + 1);
        }

        stops[i].offset = last;
    }

    return true;
}

} // namespace

void fillCssGradients(std::string_view background, const SVGElement* element, const Color& currentColor, const Rect& box, float opacity, Canvas& canvas, const Transform& transform)
{
    // The first one is above the rest.
    const auto layers = splitCss(background, ',');
    for(auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
        const auto words = splitCss(*layer);
        const auto gradient = std::find_if(words.begin(), words.end(), [](auto word) { return word.find("-gradient(") != std::string_view::npos; });
        if(gradient == words.end() || gradient->back() != ')')
            continue;
        const auto isConic = gradient->substr(0, 15) == "conic-gradient(";
        const auto isRadial = gradient->substr(0, 16) == "radial-gradient(";
        if(!isConic && !isRadial && gradient->substr(0, 16) != "linear-gradient(")
            continue;
        const auto open = gradient->find('(');
        const auto parts = splitCss(gradient->substr(open + 1, gradient->length() - open - 2), ',');
        if(parts.empty())
            continue;
        // Its place and, after a slash, its size.
        auto rect = box;
        std::string position;
        if(const auto slash = std::find(words.begin(), words.end(), "/"); slash != words.end()) {
            for(auto word = words.begin(); word != slash; ++word)
                position += word == gradient ? std::string() : std::string(*word) + ' ';
            LengthContext lengthContext(element);
            float* const sizes[] = {&rect.w, &rect.h};
            for(int i = 0; i < 2 && slash + i + 1 != words.end(); ++i) {
                Length size;
                if(!size.parse(slash[i + 1], LengthNegativeMode::Forbid))
                    break;
                *sizes[i] = size.units() == LengthUnits::Percent ? *sizes[i] * size.value() / 100.f : lengthContext.valueForLength(size, LengthDirection::Diagonal);
            }

            const auto origin = element->pointInBox(Rect(box.x, box.y, box.w - rect.w, box.h - rect.h), position.empty() ? "0% 0%" : position);
            rect.x = origin.x;
            rect.y = origin.y;
        }

        if(rect.isEmpty())
            continue;
        // The first part can be the direction and not a color.
        const auto shape = splitCss(parts[0]);
        auto angle = isConic ? 0.f : kPi;
        auto center = Point(rect.x + rect.w / 2.f, rect.y + rect.h / 2.f);
        auto isShape = false, isCircle = false, isNearest = false, isSide = false;
        std::vector<float> sizes;
        for(size_t i = 0; i < shape.size(); ++i) {
            if(isConic && shape[i] == "from" && i + 1 < shape.size()) {
                angle = parseAngle(shape[++i]).value_or(0.f) * kPi / 180.f;
                isShape = true;
            } else if((isConic || isRadial) && shape[i] == "at" && i + 1 < shape.size()) {
                center = element->pointInBox(rect, parts[0].substr(static_cast<size_t>(shape[i + 1].data() - parts[0].data())));
                isShape = true;
                break;
            } else if(isRadial) {
                Length size;
                if(shape[i] == "circle" || shape[i] == "ellipse") {
                    isCircle = shape[i] == "circle";
                } else if(shape[i].substr(0, 8) == "closest-" || shape[i].substr(0, 9) == "farthest-") {
                    isNearest = shape[i].front() == 'c';
                    isSide = shape[i].back() == 'e';
                } else if(size.parse(shape[i], LengthNegativeMode::Forbid)) {
                    sizes.push_back(size.units() == LengthUnits::Percent ? size.value() * (sizes.empty() ? rect.w : rect.h) / 100.f : LengthContext(element).valueForLength(size, LengthDirection::Diagonal));
                } else {
                    break;
                }

                isShape = true;
            } else if(!isConic && shape[i] == "to") {
                // Towards a corner, the line of the middle goes through the other two.
                auto x = 0.f, y = 0.f;
                for(++i; i < shape.size(); ++i) {
                    x += shape[i] == "right" ? 1.f : shape[i] == "left" ? -1.f : 0.f;
                    y += shape[i] == "bottom" ? 1.f : shape[i] == "top" ? -1.f : 0.f;
                }

                angle = x != 0.f && y != 0.f ? std::atan2(x * rect.h, -y * rect.w) : std::atan2(x, -y);
                isShape = true;
            } else if(const auto value = parseAngle(shape[i]); !isConic && value && shape.size() == 1) {
                angle = *value * kPi / 180.f;
                isShape = true;
            }
        }

        auto radius = Point(1.f, 1.f);
        if(isRadial) {
            auto pick = [&](float a, float b) { return isNearest ? std::min(std::abs(a), std::abs(b)) : std::max(std::abs(a), std::abs(b)); };
            radius = Point(pick(center.x - rect.x, rect.right() - center.x), pick(center.y - rect.y, rect.bottom() - center.y));
            if(!sizes.empty())
                radius = Point(sizes.front(), sizes.back());
            else if(isCircle)
                radius.x = radius.y = isSide ? pick(radius.x, radius.y) : std::hypot(radius.x, radius.y);
            else if(!isSide) {
                radius = Point(radius.x * PLUTOVG_SQRT2, radius.y * PLUTOVG_SQRT2);
            }

            radius = Point(std::max(radius.x, 1e-3f), std::max(radius.y, 1e-3f));
        }

        const auto length = isRadial ? radius.x : std::abs(std::sin(angle)) * rect.w + std::abs(std::cos(angle)) * rect.h;
        std::vector<Stop> stops;
        if(!parseStops(parts, isShape ? 1 : 0, isConic, length, element, currentColor, stops))
            continue;
        // It is drawn dot by dot, with the colors already mixed.
        constexpr int kColors = 1024;
        uint32_t colors[kColors + 1];
        size_t next = 0;
        for(int i = 0; i <= kColors; ++i) {
            const auto offset = static_cast<float>(i) / kColors;
            while(next < stops.size() && *stops[next].offset <= offset)
                ++next;
            const auto& from = stops[next == 0 ? 0 : next - 1];
            const auto& to = stops[std::min(next, stops.size() - 1)];
            colors[i] = mixColors(from.color, to.color, *to.offset > *from.offset ? (offset - *from.offset) / (*to.offset - *from.offset) : 0.f, opacity);
        }

        Path path;
        path.addRect(rect);
        auto area = transform.mapRect(rect);
        area.intersect(canvas.extents());
        auto matrix = transform.matrix();
        if(area.isEmpty() || !plutovg_matrix_invert(&matrix, nullptr))
            continue;
        const auto source = Canvas::create(area);
        const auto inverse = transform.inverse();
        const auto stride = plutovg_surface_get_stride(source->surface());
        for(int y = 0; y < source->height(); ++y) {
            const auto row = reinterpret_cast<uint32_t*>(plutovg_surface_get_data(source->surface()) + static_cast<size_t>(y) * stride);
            for(int x = 0; x < source->width(); ++x) {
                const auto point = inverse.mapPoint(Point(source->x() + x + 0.5f, source->y() + y + 0.5f));
                const auto dx = point.x - center.x, dy = point.y - center.y;
                auto offset = isConic ? (std::atan2(dx, -dy) - angle) / (2.f * kPi) : (dx * std::sin(angle) - dy * std::cos(angle)) / length + 0.5f;
                if(isRadial)
                    offset = std::hypot(dx / radius.x, dy / radius.y);
                if(isConic)
                    offset -= std::floor(offset);
                row[x] = colors[std::clamp(static_cast<int>(offset * kColors + 0.5f), 0, kColors)];
            }
        }

        canvas.save();
        canvas.clipPath(path, FillRule::NonZero, transform);
        canvas.blendCanvas(*source, BlendMode::Src_Over, 1.f);
        canvas.restore();
    }
}

} // namespace lunasvg
