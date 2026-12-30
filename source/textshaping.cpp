#include "textshaping.h"
#include "svgproperty.h"

#include <hb.h>
#include <hb-ot.h>
#include <SheenBidi/SheenBidi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace lunasvg {

template<typename T, void(*Destroy)(T*)>
struct HbDeleter {
    void operator()(T* value) const { Destroy(value); }
};

using HbFont = std::unique_ptr<hb_font_t, HbDeleter<hb_font_t, hb_font_destroy>>;
using HbBuffer = std::unique_ptr<hb_buffer_t, HbDeleter<hb_buffer_t, hb_buffer_destroy>>;
using HbDrawFuncs = std::unique_ptr<hb_draw_funcs_t, HbDeleter<hb_draw_funcs_t, hb_draw_funcs_destroy>>;
using HbPaintFuncs = std::unique_ptr<hb_paint_funcs_t, HbDeleter<hb_paint_funcs_t, hb_paint_funcs_destroy>>;

static hb_draw_funcs_t* glyphDrawFuncs()
{
    static const HbDrawFuncs funcs = []() {
        HbDrawFuncs funcs(hb_draw_funcs_create());
        hb_draw_funcs_set_move_to_func(funcs.get(), [](hb_draw_funcs_t*, void* path, hb_draw_state_t*, float x, float y, void*) {
            static_cast<Path*>(path)->moveTo(x, y);
        }, nullptr, nullptr);
        hb_draw_funcs_set_line_to_func(funcs.get(), [](hb_draw_funcs_t*, void* path, hb_draw_state_t*, float x, float y, void*) {
            static_cast<Path*>(path)->lineTo(x, y);
        }, nullptr, nullptr);
        hb_draw_funcs_set_quadratic_to_func(funcs.get(), [](hb_draw_funcs_t*, void* path, hb_draw_state_t* state, float x1, float y1, float x, float y, void*) {
            static_cast<Path*>(path)->cubicTo(state->current_x + (x1 - state->current_x) * 2.f / 3.f, state->current_y + (y1 - state->current_y) * 2.f / 3.f,
                x + (x1 - x) * 2.f / 3.f, y + (y1 - y) * 2.f / 3.f, x, y);
        }, nullptr, nullptr);
        hb_draw_funcs_set_cubic_to_func(funcs.get(), [](hb_draw_funcs_t*, void* path, hb_draw_state_t*, float x1, float y1, float x2, float y2, float x, float y, void*) {
            static_cast<Path*>(path)->cubicTo(x1, y1, x2, y2, x, y);
        }, nullptr, nullptr);
        hb_draw_funcs_set_close_path_func(funcs.get(), [](hb_draw_funcs_t*, void* path, hb_draw_state_t*, void*) {
            static_cast<Path*>(path)->close();
        }, nullptr, nullptr);
        hb_draw_funcs_make_immutable(funcs.get());
        return funcs;
    }();

    return funcs.get();
}

// What HarfBuzz needs of a font face, in the units of the font.
struct ShapingFace {
    FontFace face;
    HbFont font;
    float unitsPerEm = 1.f;
    bool hasColors = false;
    bool isBold = false;
    bool isItalic = false;
    float minWeight = 0.f; // of the ones that can have any
    float maxWeight = 0.f;
    ShapingFace* plain = this; // without the changes made to the outline
    std::unordered_map<uint32_t, Path> paths;
    std::mutex mutex;

    explicit ShapingFace(const FontFace& face)
        : face(face)
    {
        unsigned int length = 0;
        int index = 0;
        auto data = plutovg_font_face_get_data(face.get(), &length, &index);
        auto blob = hb_blob_create(static_cast<const char*>(data), length, HB_MEMORY_MODE_READONLY, nullptr, nullptr);
        auto hbFace = hb_face_create(blob, index);
        unitsPerEm = static_cast<float>(hb_face_get_upem(hbFace));
        hasColors = hb_ot_color_has_paint(hbFace) || hb_ot_color_has_layers(hbFace);
        font.reset(hb_font_create(hbFace));

        // The weight, and whether it is italic or oblique, as the OS/2 table says.
        auto table = hb_face_reference_table(hbFace, HB_TAG('O', 'S', '/', '2'));
        unsigned int tableLength = 0;
        const auto style = reinterpret_cast<const uint8_t*>(hb_blob_get_data(table, &tableLength));
        if(tableLength >= 64) {
            isBold = (style[4] << 8 | style[5]) >= 600;
            isItalic = (style[63] & 0x01) || (style[62] & 0x02);
        }

        hb_blob_destroy(table);
        hb_ot_var_axis_info_t axis;
        if(hb_ot_var_find_axis_info(hbFace, HB_TAG('w', 'g', 'h', 't'), &axis)) {
            minWeight = axis.min_value;
            maxWeight = axis.max_value;
        }

        hb_face_destroy(hbFace);
        hb_blob_destroy(blob);
    }

    Path glyphPath(uint32_t glyph)
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = paths.find(glyph);
        if(it == paths.end()) {
            Path path;
            hb_font_draw_glyph(font.get(), glyph, glyphDrawFuncs(), &path);
            it = paths.emplace(glyph, std::move(path)).first;
        }

        return it->second;
    }
};

struct FaceEntries {
    std::unique_ptr<ShapingFace> plain;
    std::unordered_map<int, std::unique_ptr<ShapingFace>> changed; // bolder, slanted or with another weight
};

static std::mutex faceMutex;

static std::unordered_map<const plutovg_font_face_t*, FaceEntries>& shapingFaces()
{
    static std::unordered_map<const plutovg_font_face_t*, FaceEntries> faces;
    return faces;
}

static ShapingFace& shapingFace(const FontFace& face, float weight, bool isItalic)
{
    std::lock_guard<std::mutex> lock(faceMutex);
    auto& entries = shapingFaces()[face.get()];
    if(entries.plain == nullptr)
        entries.plain = std::make_unique<ShapingFace>(face);
    auto& plain = *entries.plain;
    const auto isVariable = plain.minWeight < plain.maxWeight;
    const auto needsBold = !isVariable && weight > 500.f && !plain.isBold && !plain.hasColors;
    const auto needsSlant = isItalic && !plain.isItalic;
    if(!isVariable && !needsBold && !needsSlant)
        return plain;
    const auto ownWeight = isVariable ? static_cast<int>(std::clamp(weight, plain.minWeight, plain.maxWeight)) : 0;
    auto& entry = entries.changed[ownWeight * 4 + (needsBold ? 1 : 0) + (needsSlant ? 2 : 0)];
    if(entry == nullptr) {
        entry = std::make_unique<ShapingFace>(face);
        entry->plain = &plain;
        if(isVariable) {
            const hb_variation_t variation = {HB_TAG('w', 'g', 'h', 't'), static_cast<float>(ownWeight)};
            hb_font_set_variations(entry->font.get(), &variation, 1);
        }

        if(needsBold)
            hb_font_set_synthetic_bold(entry->font.get(), 1.f / 32.f, 1.f / 32.f, true);
        if(needsSlant) {
            hb_font_set_synthetic_slant(entry->font.get(), 0.25f);
        }
    }

    return *entry;
}

void describeFace(const FontFace& face, bool isBold, bool isItalic)
{
    auto& plain = shapingFace(face, 400.f, false);
    plain.plain->isBold = isBold;
    plain.plain->isItalic = isItalic;
}

void forgetFace(const FontFace& face)
{
    std::lock_guard<std::mutex> lock(faceMutex);
    shapingFaces().erase(face.get());
}

std::vector<FontFeature> fontFeatures(int variant, bool hasKerning, std::string_view settings)
{
    static const struct {
        int variant;
        uint32_t tag;
    } tags[] = {
        {FontVariantSmallCaps, HB_TAG('s', 'm', 'c', 'p')}, {FontVariantAllSmallCaps, HB_TAG('c', '2', 's', 'c')},
        {FontVariantLining, HB_TAG('l', 'n', 'u', 'm')}, {FontVariantOldstyle, HB_TAG('o', 'n', 'u', 'm')},
        {FontVariantProportional, HB_TAG('p', 'n', 'u', 'm')}, {FontVariantTabular, HB_TAG('t', 'n', 'u', 'm')},
        {FontVariantDiagonal, HB_TAG('f', 'r', 'a', 'c')}, {FontVariantStacked, HB_TAG('a', 'f', 'r', 'c')},
        {FontVariantOrdinal, HB_TAG('o', 'r', 'd', 'n')}, {FontVariantSlashedZero, HB_TAG('z', 'e', 'r', 'o')},
        {FontVariantDiscretionary, HB_TAG('d', 'l', 'i', 'g')}
    };

    std::vector<FontFeature> features;
    for(const auto& tag : tags) {
        if(variant & tag.variant) {
            features.push_back({tag.tag, 1});
        }
    }

    if(variant & FontVariantNoLigatures) {
        features.push_back({HB_TAG('l', 'i', 'g', 'a'), 0});
        features.push_back({HB_TAG('c', 'l', 'i', 'g'), 0});
    }

    if(!hasKerning)
        features.push_back({HB_TAG('k', 'e', 'r', 'n'), 0});

    // The last ones win. Something wrong makes the whole list invalid.
    const auto count = features.size();
    while(!settings.empty()) {
        auto item = settings.substr(0, settings.find(','));
        settings.remove_prefix(std::min(settings.length(), item.length() + 1));
        const auto start = item.find_first_not_of(" \t\r\n");
        if(start == std::string_view::npos || item.length() < start + 6 || (item[start] != '"' && item[start] != '\'') || item[start + 5] != item[start]) {
            features.resize(count);
            break;
        }

        const auto tag = item.substr(start + 1, 4);
        item.remove_prefix(start + 6);
        const auto digit = item.find_first_of("0123456789");
        const auto value = item.find("off") != std::string_view::npos ? 0u : digit == std::string_view::npos ? 1u : static_cast<uint32_t>(item[digit] - '0');
        features.push_back({HB_TAG(tag[0], tag[1], tag[2], tag[3]), value});
    }

    return features;
}

GlyphRun::GlyphRun(std::u32string_view text, size_t contextOffset, size_t offset, size_t length, const Font& font, const TextStyle& style, const float* spacing, float* advances)
    : m_font(font)
{
    if(length == 0 || font.isNull())
        return;
    auto& face = shapingFace(font.face(), style.weight, style.isItalic);
    m_face = &face;
    m_hasColors = style.isColor && face.hasColors;
    HbBuffer buffer(hb_buffer_create());
    // HarfBuzz only looks at a few characters around the piece.
    constexpr size_t kContext = 16;
    const auto start = offset - std::min(offset - contextOffset, kContext);
    const auto end = std::min(text.length(), offset + length + kContext);
    hb_buffer_add_utf32(buffer.get(), reinterpret_cast<const uint32_t*>(text.data() + start), static_cast<int>(end - start),
        static_cast<unsigned int>(offset - start), static_cast<int>(length));
    hb_buffer_set_direction(buffer.get(), style.isRightToLeft ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    hb_buffer_set_script(buffer.get(), style.script ? static_cast<hb_script_t>(style.script) : HB_SCRIPT_LATIN);

    // Letters that are spaced are not joined in ligatures.
    const auto isSpaced = std::any_of(spacing + offset, spacing + offset + length, [](auto value) { return value != 0.f; });
    std::vector<hb_feature_t> features;
    if(isSpaced) {
        features.push_back({HB_TAG('l', 'i', 'g', 'a'), 0, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END});
        features.push_back({HB_TAG('c', 'l', 'i', 'g'), 0, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END});
    }

    if(style.features) {
        for(const auto& feature : *style.features) {
            features.push_back({feature.tag, feature.value, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END});
        }
    }

    hb_shape(face.font.get(), buffer.get(), features.data(), static_cast<unsigned int>(features.size()));

    unsigned int count = 0;
    const auto infos = hb_buffer_get_glyph_infos(buffer.get(), &count);
    const auto positions = hb_buffer_get_glyph_positions(buffer.get(), &count);
    const auto scale = font.size() / face.unitsPerEm;
    const auto spacingOf = [&](unsigned int i) { return spacing[start + infos[i].cluster]; };

    if(advances) {
        for(unsigned int i = 0; i < count; ++i) {
            advances[start + infos[i].cluster] += positions[i].x_advance * scale;
            if(i + 1 == count || infos[i].cluster != infos[i + 1].cluster) {
                advances[start + infos[i].cluster] += spacingOf(i);
            }
        }
    }

    auto x = 0.f;
    m_glyphs.reserve(count);
    for(unsigned int i = 0; i < count; ++i) {
        // The space goes after the letter, that is, to its left when they go from right to left.
        if(style.isRightToLeft && i > 0 && infos[i].cluster != infos[i - 1].cluster)
            x += spacingOf(i);
        m_glyphs.push_back({infos[i].codepoint, x + positions[i].x_offset * scale, -positions[i].y_offset * scale});
        x += positions[i].x_advance * scale;
        if(!style.isRightToLeft && i + 1 < count && infos[i].cluster != infos[i + 1].cluster) {
            x += spacingOf(i);
        }
    }

    m_width = x;
    if(count > 0) {
        m_trailingSpacing = spacingOf(style.isRightToLeft ? 0 : count - 1);
    }
}

Path GlyphRun::path(const Point& origin) const
{
    Path path;
    if(m_glyphs.empty())
        return path;
    auto& face = *m_face;
    const auto scale = m_font.size() / face.unitsPerEm;
    for(const auto& glyph : m_glyphs)
        path.addPath(face.glyphPath(glyph.index), Transform(scale, 0, 0, -scale, origin.x + glyph.x, origin.y + glyph.y));
    return path;
}

std::vector<std::pair<float, float>> GlyphRun::intercepts(const Point& origin, float top, float bottom) const
{
    std::vector<std::pair<float, float>> gaps;
    if(m_glyphs.empty() || m_hasColors)
        return gaps;
    const auto scale = m_font.size() / m_face->unitsPerEm;
    struct Band {
        float top, bottom, left, right;
        plutovg_point_t first, last;

        void add(const plutovg_point_t& point)
        {
            auto a = last, b = point;
            last = point;
            if(a.y > b.y)
                std::swap(a, b);
            if(b.y < top || a.y > bottom)
                return;
            auto at = [&](float y) { return b.y > a.y ? a.x + (b.x - a.x) * std::clamp((y - a.y) / (b.y - a.y), 0.f, 1.f) : a.x; };
            for(auto x : {at(top), at(bottom), a.y >= top ? a.x : at(top), b.y <= bottom ? b.x : at(bottom)}) {
                left = std::min(left, x);
                right = std::max(right, x);
            }
        }
    };

    for(const auto& glyph : m_glyphs) {
        Path outline;
        outline.addPath(m_face->glyphPath(glyph.index), Transform(scale, 0, 0, -scale, origin.x + glyph.x, origin.y + glyph.y));
        if(outline.isEmpty())
            continue;
        if(const auto bounds = outline.boundingRect(); bounds.bottom() <= top || bounds.y >= bottom)
            continue;
        Band band = {top, bottom, 1e9f, -1e9f, {0.f, 0.f}, {0.f, 0.f}};
        plutovg_path_traverse_flatten(outline.data(), [](void* closure, plutovg_path_command_t command, const plutovg_point_t* points, int) {
            auto& band = *static_cast<Band*>(closure);
            if(command == PLUTOVG_PATH_COMMAND_MOVE_TO)
                band.first = band.last = points[0];
            else
                band.add(command == PLUTOVG_PATH_COMMAND_CLOSE ? band.first : points[0]);
        }, &band);
        if(band.left < band.right) {
            gaps.emplace_back(band.left, band.right);
        }
    }

    std::sort(gaps.begin(), gaps.end());
    return gaps;
}

void GlyphRun::fill(Canvas& canvas, const Point& origin, const Transform& transform) const
{
    if(auto outline = path(origin); !outline.isEmpty()) {
        canvas.fillPath(outline, FillRule::NonZero, transform);
    }
}

void GlyphRun::stroke(Canvas& canvas, const StrokeData& strokeData, const Point& origin, const Transform& transform) const
{
    if(auto outline = path(origin); !outline.isEmpty()) {
        canvas.strokePath(outline, strokeData, transform);
    }
}

// Draws the glyphs that are made of layers with colors and gradients.
class ColorGlyphPainter {
public:
    ColorGlyphPainter(Canvas& canvas, ShapingFace& face, const Color& foreground)
        : m_face(face), m_foreground(foreground)
    {
        m_canvases.push_back(&canvas);
    }

    bool paint(uint32_t glyph, const Transform& transform)
    {
        m_transforms.assign(1, transform);
        m_clips.clear();
        const auto isPainted = hb_font_paint_glyph_or_fail(m_face.font.get(), glyph, funcs(), this, 0,
            HB_COLOR(m_foreground.blue(), m_foreground.green(), m_foreground.red(), m_foreground.alpha()));
        m_canvases.resize(1);
        m_groups.clear();
        return isPainted;
    }

private:
    struct Clip {
        Path path;
        Transform transform;
        bool isBounds;
    };

    struct ColorLine {
        GradientStops stops;
        float first = 0.f;
        float last = 1.f;
        SpreadMethod spread = SpreadMethod::Pad;
    };

    static hb_paint_funcs_t* funcs();
    static ColorGlyphPainter& self(void* data) { return *static_cast<ColorGlyphPainter*>(data); }

    static GradientStop makeStop(float offset, hb_color_t color)
    {
        return {offset, {hb_color_get_red(color) / 255.f, hb_color_get_green(color) / 255.f, hb_color_get_blue(color) / 255.f, hb_color_get_alpha(color) / 255.f}};
    }

    // The stops, from 0 to 1, and the part of the gradient that they take.
    static ColorLine makeColorLine(hb_color_line_t* line)
    {
        ColorLine result;
        std::vector<hb_color_stop_t> stops(hb_color_line_get_color_stops(line, 0, nullptr, nullptr));
        auto count = static_cast<unsigned int>(stops.size());
        hb_color_line_get_color_stops(line, 0, &count, stops.data());
        stops.resize(std::min<size_t>(count, stops.size()));
        std::stable_sort(stops.begin(), stops.end(), [](const auto& a, const auto& b) { return a.offset < b.offset; });
        if(!stops.empty()) {
            result.first = stops.front().offset;
            result.last = stops.back().offset;
        }

        const auto length = result.last - result.first;
        for(const auto& stop : stops)
            result.stops.push_back(makeStop(length > 0.f ? (stop.offset - result.first) / length : 0.f, stop.color));
        switch(hb_color_line_get_extend(line)) {
        case HB_PAINT_EXTEND_REPEAT:
            result.spread = SpreadMethod::Repeat;
            break;
        case HB_PAINT_EXTEND_REFLECT:
            result.spread = SpreadMethod::Reflect;
            break;
        default:
            break;
        }

        return result;
    }

    // Fills what the clips leave. The paint is set by a function that is given the transform from its coordinates to those of the shape.
    template<typename SetPaint>
    void fill(const SetPaint& setPaint)
    {
        const Clip* shape = nullptr;
        for(const auto& clip : m_clips) {
            if(shape == nullptr || !clip.isBounds) {
                shape = &clip;
            }
        }

        if(shape == nullptr || shape->path.isEmpty())
            return;
        auto& canvas = *m_canvases.back();
        canvas.save();
        for(const auto& clip : m_clips) {
            if(&clip != shape && !clip.isBounds) {
                canvas.clipPath(clip.path, FillRule::NonZero, clip.transform);
            }
        }

        setPaint(canvas, shape->transform.inverse() * m_transforms.back());
        canvas.fillPath(shape->path, FillRule::NonZero, shape->transform);
        canvas.restore();
    }

    void fillColor(const GradientStop& stop)
    {
        fill([&](Canvas& canvas, const Transform&) { canvas.setColor(stop.color.r, stop.color.g, stop.color.b, stop.color.a); });
    }

    void fillLinear(hb_color_line_t* colorLine, float x0, float y0, float x1, float y1, float x2, float y2)
    {
        auto line = makeColorLine(colorLine);
        if(line.stops.empty())
            return;
        // The colors do not change along the line from the first point to the third one.
        const auto dx = x2 - x0;
        const auto dy = y2 - y0;
        if(const auto length = dx * dx + dy * dy; length > 0.f) {
            const auto t = ((x1 - x0) * dx + (y1 - y0) * dy) / length;
            x1 -= dx * t;
            y1 -= dy * t;
        }

        if((x0 == x1 && y0 == y1) || line.first == line.last)
            return fillColor(line.stops.back());
        fill([&](Canvas& canvas, const Transform& transform) {
            canvas.setLinearGradient(x0 + (x1 - x0) * line.first, y0 + (y1 - y0) * line.first, x0 + (x1 - x0) * line.last, y0 + (y1 - y0) * line.last,
                line.spread, line.stops, transform);
        });
    }

    void fillRadial(hb_color_line_t* colorLine, float x0, float y0, float r0, float x1, float y1, float r1)
    {
        auto line = makeColorLine(colorLine);
        if(line.stops.empty())
            return;
        auto at = [](float a, float b, float t) { return a + (b - a) * t; };
        const auto r = at(r0, r1, line.last);
        const auto fr = at(r0, r1, line.first);
        if(r <= 0.f || line.first == line.last)
            return fillColor(line.stops.back());
        fill([&](Canvas& canvas, const Transform& transform) {
            canvas.setRadialGradient(at(x0, x1, line.last), at(y0, y1, line.last), r, at(x0, x1, line.first), at(y0, y1, line.first), std::max(0.f, fr),
                line.spread, line.stops, transform);
        });
    }

    // plutovg has no gradients around a point, so it is made of thin slices.
    void fillSweep(hb_color_line_t* colorLine, float x0, float y0, float start, float end)
    {
        auto line = makeColorLine(colorLine);
        if(line.stops.empty())
            return;
        const auto first = start + (end - start) * line.first;
        const auto last = start + (end - start) * line.last;
        if(first == last)
            return fillColor(line.stops.back());
        constexpr int kSlices = 90;
        constexpr float kSlice = 2.f * PLUTOVG_PI / kSlices;
        constexpr float kRadius = 1e5f;
        for(int i = 0; i < kSlices; ++i) {
            const auto angle = i * kSlice;
            auto t = (angle + kSlice / 2.f - first) / (last - first);
            if(line.spread == SpreadMethod::Repeat) {
                t -= std::floor(t);
            } else if(line.spread == SpreadMethod::Reflect) {
                t = std::fabs(t - 2.f * std::floor(t / 2.f + 0.5f));
            }

            auto next = std::find_if(line.stops.begin(), line.stops.end(), [t](const auto& stop) { return stop.offset >= t; });
            auto stop = next == line.stops.end() ? line.stops.back() : *next;
            if(next != line.stops.begin() && next != line.stops.end()) {
                const auto& previous = *(next - 1);
                const auto weight = (t - previous.offset) / (next->offset - previous.offset);
                stop.color.r = previous.color.r + (next->color.r - previous.color.r) * weight;
                stop.color.g = previous.color.g + (next->color.g - previous.color.g) * weight;
                stop.color.b = previous.color.b + (next->color.b - previous.color.b) * weight;
                stop.color.a = previous.color.a + (next->color.a - previous.color.a) * weight;
            }

            // Each one goes on under the next, so that there is no gap between them.
            const auto until = i + 1 < kSlices ? angle + kSlice * 1.5f : angle + kSlice;
            Path slice;
            slice.moveTo(x0, y0);
            slice.lineTo(x0 + kRadius * std::cos(angle), y0 + kRadius * std::sin(angle));
            slice.lineTo(x0 + kRadius * std::cos(until), y0 + kRadius * std::sin(until));
            slice.close();
            m_clips.insert(m_clips.begin(), Clip{std::move(slice), m_transforms.back(), false});
            fillColor(stop);
            m_clips.erase(m_clips.begin());
        }
    }

    void pushGroup()
    {
        // Several levels are only used by a few glyphs, and a font that is not right could ask for any number of them.
        const auto extents = m_canvases.back()->extents();
        if(m_groups.size() < 8)
            m_groups.push_back(Canvas::create(extents));
        else
            m_groups.push_back(m_groups.back());
        m_canvases.push_back(m_groups.back().get());
    }

    void popGroup(hb_paint_composite_mode_t mode)
    {
        if(m_groups.empty())
            return;
        auto source = m_groups.back();
        m_groups.pop_back();
        m_canvases.pop_back();
        auto& destination = *m_canvases.back();
        if(&destination == source.get())
            return;
        switch(mode) {
        case HB_PAINT_COMPOSITE_MODE_DEST:
            break;
        case HB_PAINT_COMPOSITE_MODE_SRC:
            destination.blendCanvas(*source, BlendMode::Src, 1.f);
            break;
        case HB_PAINT_COMPOSITE_MODE_SRC_IN:
            source->blendCanvas(destination, BlendMode::Dst_In, 1.f);
            destination.blendCanvas(*source, BlendMode::Src, 1.f);
            break;
        case HB_PAINT_COMPOSITE_MODE_SRC_OUT:
            source->blendCanvas(destination, BlendMode::Dst_Out, 1.f);
            destination.blendCanvas(*source, BlendMode::Src, 1.f);
            break;
        case HB_PAINT_COMPOSITE_MODE_SRC_ATOP:
            source->blendCanvas(destination, BlendMode::Dst_In, 1.f);
            destination.blendCanvas(*source, BlendMode::Src_Over, 1.f);
            break;
        case HB_PAINT_COMPOSITE_MODE_DEST_IN:
            destination.blendCanvas(*source, BlendMode::Dst_In, 1.f);
            break;
        case HB_PAINT_COMPOSITE_MODE_DEST_OUT:
            destination.blendCanvas(*source, BlendMode::Dst_Out, 1.f);
            break;
        default:
            destination.blendCanvas(*source, BlendMode::Src_Over, 1.f);
            break;
        }
    }

    ShapingFace& m_face;
    const Color m_foreground;
    std::vector<Canvas*> m_canvases;
    std::vector<std::shared_ptr<Canvas>> m_groups;
    std::vector<Transform> m_transforms;
    std::vector<Clip> m_clips;
};

hb_paint_funcs_t* ColorGlyphPainter::funcs()
{
    static const HbPaintFuncs funcs = []() {
        HbPaintFuncs funcs(hb_paint_funcs_create());
        hb_paint_funcs_set_push_transform_func(funcs.get(), [](hb_paint_funcs_t*, void* data, float xx, float yx, float xy, float yy, float dx, float dy, void*) {
            auto& transforms = self(data).m_transforms;
            transforms.push_back(transforms.back() * Transform(xx, yx, xy, yy, dx, dy));
        }, nullptr, nullptr);
        hb_paint_funcs_set_pop_transform_func(funcs.get(), [](hb_paint_funcs_t*, void* data, void*) {
            if(auto& transforms = self(data).m_transforms; transforms.size() > 1) {
                transforms.pop_back();
            }
        }, nullptr, nullptr);
        hb_paint_funcs_set_push_clip_glyph_func(funcs.get(), [](hb_paint_funcs_t*, void* data, hb_codepoint_t glyph, hb_font_t*, void*) {
            auto& painter = self(data);
            // The slant is already in the transform.
            painter.m_clips.push_back({painter.m_face.plain->glyphPath(glyph), painter.m_transforms.back(), false});
        }, nullptr, nullptr);
        hb_paint_funcs_set_push_clip_rectangle_func(funcs.get(), [](hb_paint_funcs_t*, void* data, float xmin, float ymin, float xmax, float ymax, void*) {
            Path path;
            path.addRect(xmin, ymin, xmax - xmin, ymax - ymin);
            auto& painter = self(data);
            painter.m_clips.push_back({std::move(path), painter.m_transforms.back(), true});
        }, nullptr, nullptr);
        hb_paint_funcs_set_pop_clip_func(funcs.get(), [](hb_paint_funcs_t*, void* data, void*) {
            if(auto& clips = self(data).m_clips; !clips.empty()) {
                clips.pop_back();
            }
        }, nullptr, nullptr);
        hb_paint_funcs_set_color_func(funcs.get(), [](hb_paint_funcs_t*, void* data, hb_bool_t, hb_color_t color, void*) {
            self(data).fillColor(makeStop(0.f, color));
        }, nullptr, nullptr);
        hb_paint_funcs_set_linear_gradient_func(funcs.get(), [](hb_paint_funcs_t*, void* data, hb_color_line_t* line, float x0, float y0, float x1, float y1, float x2, float y2, void*) {
            self(data).fillLinear(line, x0, y0, x1, y1, x2, y2);
        }, nullptr, nullptr);
        hb_paint_funcs_set_radial_gradient_func(funcs.get(), [](hb_paint_funcs_t*, void* data, hb_color_line_t* line, float x0, float y0, float r0, float x1, float y1, float r1, void*) {
            self(data).fillRadial(line, x0, y0, r0, x1, y1, r1);
        }, nullptr, nullptr);
        hb_paint_funcs_set_sweep_gradient_func(funcs.get(), [](hb_paint_funcs_t*, void* data, hb_color_line_t* line, float x0, float y0, float start, float end, void*) {
            self(data).fillSweep(line, x0, y0, start, end);
        }, nullptr, nullptr);
        hb_paint_funcs_set_push_group_func(funcs.get(), [](hb_paint_funcs_t*, void* data, void*) {
            self(data).pushGroup();
        }, nullptr, nullptr);
        hb_paint_funcs_set_pop_group_func(funcs.get(), [](hb_paint_funcs_t*, void* data, hb_paint_composite_mode_t mode, void*) {
            self(data).popGroup(mode);
        }, nullptr, nullptr);
        hb_paint_funcs_make_immutable(funcs.get());
        return funcs;
    }();

    return funcs.get();
}

void GlyphRun::drawColors(Canvas& canvas, const StrokeData* strokeData, float opacity, const Color& foreground, const Point& origin, const Transform& transform) const
{
    if(m_glyphs.empty())
        return;
    auto& face = *m_face;
    const auto scale = m_font.size() / face.unitsPerEm;
    for(const auto& glyph : m_glyphs) {
        const auto glyphTransform = transform * Transform(scale, 0, 0, -scale, origin.x + glyph.x, origin.y + glyph.y);
        hb_glyph_extents_t extents;
        if(!hb_font_get_glyph_extents(face.font.get(), glyph.index, &extents))
            continue;
        // It is drawn apart because its layers are on top of each other, and the opacity is for all of them at once.
        auto bounds = glyphTransform.mapRect(Rect(static_cast<float>(extents.x_bearing), static_cast<float>(extents.y_bearing + extents.height),
            static_cast<float>(extents.width), static_cast<float>(-extents.height)));
        bounds.inflate(1.f);
        bounds.intersect(canvas.extents());
        if(bounds.isEmpty())
            continue;
        auto layer = Canvas::create(bounds);
        if(ColorGlyphPainter(*layer, face, foreground).paint(glyph.index, glyphTransform)) {
            canvas.save();
            canvas.blendCanvas(*layer, BlendMode::Src_Over, opacity);
            canvas.restore();
        } else if(const auto outline = face.glyphPath(glyph.index); !outline.isEmpty()) {
            Path path;
            path.addPath(outline, Transform(scale, 0, 0, -scale, origin.x + glyph.x, origin.y + glyph.y));
            if(strokeData)
                canvas.strokePath(path, *strokeData, transform);
            else
                canvas.fillPath(path, FillRule::NonZero, transform);
        }
    }
}

char32_t changeCase(char32_t character, bool isUpper)
{
    // Without the functions of the system, which depend on the language it has.
    const auto isEven = character % 2 == 0;
    if(isUpper) {
        if((character >= 'a' && character <= 'z') || (character >= 0xE0 && character <= 0xFE && character != 0xF7) || (character >= 0x3B1 && character <= 0x3CB && character != 0x3C2) || (character >= 0x430 && character <= 0x44F))
            return character - 32;
        if(character >= 0x450 && character <= 0x45F)
            return character - 80;
        if(character == 0xFF)
            return 0x178;
        if(character == 0x131)
            return 'I';
        if((character >= 0x3AD && character <= 0x3AF))
            return character - 37;
        if(character == 0x3AC)
            return 0x386;
        if(character == 0x3C2)
            return 0x3A3;
    } else {
        if((character >= 'A' && character <= 'Z') || (character >= 0xC0 && character <= 0xDE && character != 0xD7) || (character >= 0x391 && character <= 0x3AB) || (character >= 0x410 && character <= 0x42F))
            return character + 32;
        if(character >= 0x400 && character <= 0x40F)
            return character + 80;
        if(character == 0x130)
            return 'i';
    }

    // In these ones each capital letter is followed by the small one.
    if((character >= 0x100 && character <= 0x137 && character != 0x130 && character != 0x131) || (character >= 0x14A && character <= 0x177) || (character >= 0x460 && character <= 0x481) || (character >= 0x48A && character <= 0x4BF) || (character >= 0x1E00 && character <= 0x1E95) || (character >= 0x1EA0 && character <= 0x1EFF))
        return isUpper ? (isEven ? character : character - 1) : (isEven ? character + 1 : character);
    if((character >= 0x139 && character <= 0x148) || (character >= 0x179 && character <= 0x17E))
        return isUpper ? (isEven ? character - 1 : character) : (isEven ? character : character + 1);
    return character;
}

bool hasSmallCapitals(const Font& font)
{
    if(font.isNull())
        return false;
    const auto face = hb_font_get_face(shapingFace(font.face(), 400.f, false).font.get());
    hb_tag_t tags[32];
    for(unsigned int start = 0;;) {
        unsigned int count = 32;
        const auto total = hb_ot_layout_table_get_feature_tags(face, HB_TAG('G', 'S', 'U', 'B'), start, &count, tags);
        if(std::find(tags, tags + count, HB_TAG('s', 'm', 'c', 'p')) != tags + count)
            return true;
        start += count;
        if(count == 0 || start >= total) {
            return false;
        }
    }
}

Font fontForText(const Font& mainFont, float weight, bool isItalic, std::u32string_view text, size_t offset)
{
    if(isColorEmoji(text, offset)) {
        static const auto face = fontFaceCache()->getFontFace("Segoe UI Emoji", 400.f, false);
        if(!face.isNull() && plutovg_font_face_has_glyph(face.get(), text[offset])) {
            return Font(face, mainFont.size());
        }
    }

    auto font = mainFont.fontForCharacter(text[offset], weight, isItalic);
    // A letter and its accents are drawn with the same font, so it must have all of them.
    for(auto next = offset + 1; next < text.length() && isClusterContinuation(text, next); ++next) {
        const auto mark = text[next];
        if(scriptOfCharacter(mark) == 0 && (mark < 0x300 || mark > 0x36F))
            continue;
        if(plutovg_font_face_has_glyph(font.face().get(), mark))
            continue;
        if(auto other = mainFont.fontForCharacter(mark, weight, isItalic); plutovg_font_face_has_glyph(other.face().get(), text[offset])) {
            return other;
        }
    }

    return font;
}

uint32_t scriptOfCharacter(char32_t character)
{
    const auto script = hb_unicode_script(hb_unicode_funcs_get_default(), character);
    if(script == HB_SCRIPT_COMMON || script == HB_SCRIPT_INHERITED || script == HB_SCRIPT_UNKNOWN || script == HB_SCRIPT_INVALID)
        return 0;
    return script;
}

bool isCursiveScript(uint32_t script)
{
    switch(static_cast<hb_script_t>(script)) {
    case HB_SCRIPT_ARABIC:
    case HB_SCRIPT_HANIFI_ROHINGYA:
    case HB_SCRIPT_MANDAIC:
    case HB_SCRIPT_MONGOLIAN:
    case HB_SCRIPT_NKO:
    case HB_SCRIPT_PHAGS_PA:
    case HB_SCRIPT_SYRIAC:
        return true;
    default:
        return false;
    }
}

std::vector<uint8_t> bidiLevels(std::u32string_view text, bool isRightToLeft)
{
    // Nothing before the Hebrew letters changes the direction.
    std::vector<uint8_t> levels;
    if(!isRightToLeft && std::all_of(text.begin(), text.end(), [](auto character) { return character < 0x590; }))
        return levels;
    SBCodepointSequence sequence = {SBStringEncodingUTF32, text.data(), text.length()};
    auto algorithm = SBAlgorithmCreate(&sequence);
    if(algorithm == nullptr)
        return levels;
    levels.assign(text.length(), isRightToLeft ? 1 : 0);
    for(size_t offset = 0; offset < text.length();) {
        auto paragraph = SBAlgorithmCreateParagraph(algorithm, offset, text.length() - offset, isRightToLeft ? 1 : 0);
        if(paragraph == nullptr)
            break;
        const auto length = SBParagraphGetLength(paragraph);
        std::copy_n(SBParagraphGetLevelsPtr(paragraph), length, levels.begin() + offset);
        SBParagraphRelease(paragraph);
        if(length == 0)
            break;
        offset += length;
    }

    SBAlgorithmRelease(algorithm);
    // The space at the end of the line goes in the direction of the line.
    for(auto i = text.length(); i > 0; --i) {
        const auto character = text[i - 1];
        if(character != ' ' && !(character >= 0x202A && character <= 0x202E) && !(character >= 0x2066 && character <= 0x2069))
            break;
        levels[i - 1] = isRightToLeft ? 1 : 0;
    }

    return levels;
}

static bool isRegionalIndicator(char32_t character) { return character >= 0x1F1E6 && character <= 0x1F1FF; }
static bool isSkinTone(char32_t character) { return character >= 0x1F3FB && character <= 0x1F3FF; }

bool isClusterContinuation(std::u32string_view text, size_t offset)
{
    if(offset == 0)
        return false;
    const auto character = text[offset];
    const auto previous = text[offset - 1];
    if(character < 0x300)
        return character == 0xAD;
    // The marks that change how the others are joined, laid out or drawn.
    if((character >= 0x200B && character <= 0x200F) || (character >= 0x202A && character <= 0x202E) || (character >= 0x2060 && character <= 0x206F)
        || (character >= 0xFE00 && character <= 0xFE0F) || character == 0xFEFF || (character >= 0xE0000 && character <= 0xE0FFF) || isSkinTone(character)) {
        return true;
    }

    auto unicode = hb_unicode_funcs_get_default();
    switch(hb_unicode_general_category(unicode, character)) {
    case HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK:
        return true;
    default:
        break;
    }

    if(previous == 0x200D && character >= 0x2190)
        return true;
    // Lam and alef are always a single glyph.
    if(previous == 0x644 && (character == 0x622 || character == 0x623 || character == 0x625 || character == 0x627))
        return true;
    if(isRegionalIndicator(character) && isRegionalIndicator(previous)) {
        size_t count = 0;
        while(count < offset && isRegionalIndicator(text[offset - 1 - count]))
            ++count;
        return count % 2 == 1;
    }

    // In the scripts of India the letters after a virama are joined to the one before it.
    return character >= 0x900 && character < 0xD80 && !(character >= 0xB80 && character < 0xC00) && scriptOfCharacter(character) == scriptOfCharacter(previous)
        && hb_unicode_combining_class(unicode, previous) == HB_UNICODE_COMBINING_CLASS_VIRAMA;
}

bool isColorEmoji(std::u32string_view text, size_t offset)
{
    const auto character = text[offset];
    const auto next = offset + 1 < text.length() ? text[offset + 1] : 0;
    if(next == 0xFE0F || isSkinTone(next))
        return true;
    if(next == 0xFE0E || character < 0x231A)
        return next == 0x20E3 && (character == '#' || character == '*' || (character >= '0' && character <= '9'));
    // The characters with the property Emoji_Presentation of Unicode 17.
    static const struct { uint32_t first, last; } ranges[] = {
        {0x231A, 0x231B}, {0x23E9, 0x23EC}, {0x23F0, 0x23F0}, {0x23F3, 0x23F3}, {0x25FD, 0x25FE}, {0x2614, 0x2615},
        {0x2648, 0x2653}, {0x267F, 0x267F}, {0x2693, 0x2693}, {0x26A1, 0x26A1}, {0x26AA, 0x26AB}, {0x26BD, 0x26BE},
        {0x26C4, 0x26C5}, {0x26CE, 0x26CE}, {0x26D4, 0x26D4}, {0x26EA, 0x26EA}, {0x26F2, 0x26F3}, {0x26F5, 0x26F5},
        {0x26FA, 0x26FA}, {0x26FD, 0x26FD}, {0x2705, 0x2705}, {0x270A, 0x270B}, {0x2728, 0x2728}, {0x274C, 0x274C},
        {0x274E, 0x274E}, {0x2753, 0x2755}, {0x2757, 0x2757}, {0x2795, 0x2797}, {0x27B0, 0x27B0}, {0x27BF, 0x27BF},
        {0x2B1B, 0x2B1C}, {0x2B50, 0x2B50}, {0x2B55, 0x2B55}, {0x1F004, 0x1F004}, {0x1F0CF, 0x1F0CF}, {0x1F18E, 0x1F18E},
        {0x1F191, 0x1F19A}, {0x1F1E6, 0x1F1FF}, {0x1F201, 0x1F201}, {0x1F21A, 0x1F21A}, {0x1F22F, 0x1F22F}, {0x1F232, 0x1F236},
        {0x1F238, 0x1F23A}, {0x1F250, 0x1F251}, {0x1F300, 0x1F320}, {0x1F32D, 0x1F335}, {0x1F337, 0x1F37C}, {0x1F37E, 0x1F393},
        {0x1F3A0, 0x1F3CA}, {0x1F3CF, 0x1F3D3}, {0x1F3E0, 0x1F3F0}, {0x1F3F4, 0x1F3F4}, {0x1F3F8, 0x1F43E}, {0x1F440, 0x1F440},
        {0x1F442, 0x1F4FC}, {0x1F4FF, 0x1F53D}, {0x1F54B, 0x1F54E}, {0x1F550, 0x1F567}, {0x1F57A, 0x1F57A}, {0x1F595, 0x1F596},
        {0x1F5A4, 0x1F5A4}, {0x1F5FB, 0x1F64F}, {0x1F680, 0x1F6C5}, {0x1F6CC, 0x1F6CC}, {0x1F6D0, 0x1F6D2}, {0x1F6D5, 0x1F6D8},
        {0x1F6DC, 0x1F6DF}, {0x1F6EB, 0x1F6EC}, {0x1F6F4, 0x1F6FC}, {0x1F7E0, 0x1F7EB}, {0x1F7F0, 0x1F7F0}, {0x1F90C, 0x1F93A},
        {0x1F93C, 0x1F945}, {0x1F947, 0x1F9FF}, {0x1FA70, 0x1FA7C}, {0x1FA80, 0x1FA8A}, {0x1FA8E, 0x1FAC6}, {0x1FAC8, 0x1FAC8},
        {0x1FACD, 0x1FADC}, {0x1FADF, 0x1FAEA}, {0x1FAEF, 0x1FAF8}
    };

    auto it = std::lower_bound(std::begin(ranges), std::end(ranges), character, [](const auto& range, auto character) { return range.last < character; });
    return it != std::end(ranges) && character >= it->first;
}

} // namespace lunasvg
