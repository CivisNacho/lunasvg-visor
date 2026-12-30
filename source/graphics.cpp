#include "graphics.h"
#include "cssfonts.h"
#include "lunasvg.h"

#include <cfloat>
#include <cmath>

namespace lunasvg {

const Color Color::Black(0xFF000000);
const Color Color::White(0xFFFFFFFF);
const Color Color::Transparent(0x00000000);

const Rect Rect::Empty(0, 0, 0, 0);
const Rect Rect::Invalid(0, 0, -1, -1);
const Rect Rect::Infinite(-FLT_MAX / 2.f, -FLT_MAX / 2.f, FLT_MAX, FLT_MAX);

Rect::Rect(const Box& box)
    : x(box.x), y(box.y), w(box.w), h(box.h)
{
}

const Transform Transform::Identity(1, 0, 0, 1, 0, 0);

Transform::Transform()
{
    plutovg_matrix_init_identity(&m_matrix);
}

Transform::Transform(float a, float b, float c, float d, float e, float f)
{
    plutovg_matrix_init(&m_matrix, a, b, c, d, e, f);
}

Transform::Transform(const Matrix& matrix)
    : Transform(matrix.a, matrix.b, matrix.c, matrix.d, matrix.e, matrix.f)
{
}

Transform Transform::operator*(const Transform& transform) const
{
    plutovg_matrix_t result;
    plutovg_matrix_multiply(&result, &transform.m_matrix, &m_matrix);
    return result;
}

Transform& Transform::operator*=(const Transform& transform)
{
    return (*this = *this * transform);
}

Transform& Transform::multiply(const Transform& transform)
{
    return (*this *= transform);
}

Transform& Transform::translate(float tx, float ty)
{
    return multiply(translated(tx, ty));
}

Transform& Transform::scale(float sx, float sy)
{
    return multiply(scaled(sx, sy));
}

Transform& Transform::rotate(float angle, float cx, float cy)
{
    return multiply(rotated(angle, cx, cy));
}

Transform& Transform::shear(float shx, float shy)
{
    return multiply(sheared(shx, shy));
}

Transform& Transform::postMultiply(const Transform& transform)
{
    return (*this = transform * *this);
}

Transform& Transform::postTranslate(float tx, float ty)
{
    return postMultiply(translated(tx, ty));
}

Transform& Transform::postScale(float sx, float sy)
{
    return postMultiply(scaled(sx, sy));
}

Transform& Transform::postRotate(float angle, float cx, float cy)
{
    return postMultiply(rotated(angle, cx, cy));
}

Transform& Transform::postShear(float shx, float shy)
{
    return postMultiply(sheared(shx, shy));
}

Transform Transform::inverse() const
{
    plutovg_matrix_t inverse;
    plutovg_matrix_invert(&m_matrix, &inverse);
    return inverse;
}

Transform& Transform::invert()
{
    plutovg_matrix_invert(&m_matrix, &m_matrix);
    return *this;
}

void Transform::reset()
{
    plutovg_matrix_init_identity(&m_matrix);
}

Point Transform::mapPoint(float x, float y) const
{
    plutovg_matrix_map(&m_matrix, x, y, &x, &y);
    return Point(x, y);
}

Point Transform::mapPoint(const Point& point) const
{
    return mapPoint(point.x, point.y);
}

Rect Transform::mapRect(const Rect& rect) const
{
    if(!rect.isValid()) {
        return Rect::Invalid;
    }

    plutovg_rect_t result = {rect.x, rect.y, rect.w, rect.h};
    plutovg_matrix_map_rect(&m_matrix, &result, &result);
    return result;
}

float Transform::xScale() const
{
    return std::sqrt(m_matrix.a * m_matrix.a + m_matrix.b * m_matrix.b);
}

float Transform::yScale() const
{
    return std::sqrt(m_matrix.c * m_matrix.c + m_matrix.d * m_matrix.d);
}

bool Transform::parse(const char* data, size_t length)
{
    return plutovg_matrix_parse(&m_matrix, data, length);
}

Transform Transform::rotated(float angle, float cx, float cy)
{
    plutovg_matrix_t matrix;
    if(cx == 0.f && cy == 0.f) {
        plutovg_matrix_init_rotate(&matrix, PLUTOVG_DEG2RAD(angle));
    } else {
        plutovg_matrix_init_translate(&matrix, cx, cy);
        plutovg_matrix_rotate(&matrix, PLUTOVG_DEG2RAD(angle));
        plutovg_matrix_translate(&matrix, -cx, -cy);
    }

    return matrix;
}

Transform Transform::scaled(float sx, float sy)
{
    plutovg_matrix_t matrix;
    plutovg_matrix_init_scale(&matrix, sx, sy);
    return matrix;
}

Transform Transform::sheared(float shx, float shy)
{
    plutovg_matrix_t matrix;
    plutovg_matrix_init_shear(&matrix, PLUTOVG_DEG2RAD(shx), PLUTOVG_DEG2RAD(shy));
    return matrix;
}

Transform Transform::translated(float tx, float ty)
{
    plutovg_matrix_t matrix;
    plutovg_matrix_init_translate(&matrix, tx, ty);
    return matrix;
}

Path::Path(const Path& path)
    : m_data(plutovg_path_reference(path.data()))
{
}

Path::Path(Path&& path)
    : m_data(path.release())
{
}

Path::~Path()
{
    plutovg_path_destroy(m_data);
}

Path& Path::operator=(const Path& path)
{
    Path(path).swap(*this);
    return *this;
}

Path& Path::operator=(Path&& path)
{
    Path(std::move(path)).swap(*this);
    return *this;
}

PathMeasure::PathMeasure(const Path& path, const Transform& transform)
{
    // Its own copy, because the path of an element is shared.
    auto copy = plutovg_path_clone(path.data());
    plutovg_path_transform(copy, &transform.matrix());

    // The curves are cut for a drawing of that size, so a tiny one is enlarged first.
    plutovg_rect_t bounds;
    plutovg_path_extents(copy, &bounds, false);
    const auto size = std::max(bounds.w, bounds.h);
    const auto scale = size > 0.f && size < 500.f ? 500.f / size : 1.f;
    plutovg_matrix_t matrix = { scale, 0, 0, scale, 0, 0 };
    plutovg_path_transform(copy, &matrix);
    plutovg_path_traverse_flatten(copy, traverse, this);
    plutovg_path_destroy(copy);
    m_length /= scale;
    m_current.scale(1.f / scale);
    for(auto& segment : m_segments) {
        segment.from.scale(1.f / scale);
        segment.to.scale(1.f / scale);
        segment.start /= scale;
        segment.length /= scale;
    }
}

void PathMeasure::traverse(void* closure, plutovg_path_command_t command, const plutovg_point_t* points, int)
{
    auto self = static_cast<PathMeasure*>(closure);
    if(command == PLUTOVG_PATH_COMMAND_MOVE_TO) {
        self->m_first = self->m_current = Point(points[0].x, points[0].y);
        return;
    }

    const auto to = command == PLUTOVG_PATH_COMMAND_CLOSE ? self->m_first : Point(points[0].x, points[0].y);
    const auto length = std::hypot(to.x - self->m_current.x, to.y - self->m_current.y);
    if(length > 0.f) {
        self->m_segments.push_back({self->m_current, to, self->m_length, length});
        self->m_length += length;
    }

    self->m_current = to;
}

bool PathMeasure::pointAt(float distance, Point& point, float& angle) const
{
    if(m_segments.empty())
        point = m_current;
    if(m_segments.empty() || !(distance >= 0.f && distance <= m_length))
        return false;
    auto it = std::upper_bound(m_segments.begin(), m_segments.end(), distance, [](float value, const Segment& segment) { return value < segment.start; });
    const auto& segment = *std::prev(it);
    const auto t = std::min(1.f, (distance - segment.start) / segment.length);
    point = Point(segment.from.x + (segment.to.x - segment.from.x) * t, segment.from.y + (segment.to.y - segment.from.y) * t);
    angle = std::atan2(segment.to.y - segment.from.y, segment.to.x - segment.from.x);
    return true;
}

void Path::moveTo(float x, float y)
{
    plutovg_path_move_to(ensure(), x, y);
}

void Path::lineTo(float x, float y)
{
    plutovg_path_line_to(ensure(), x, y);
}

void Path::quadTo(float x1, float y1, float x2, float y2)
{
    plutovg_path_quad_to(ensure(), x1, y1, x2, y2);
}

void Path::cubicTo(float x1, float y1, float x2, float y2, float x3, float y3)
{
    plutovg_path_cubic_to(ensure(), x1, y1, x2, y2, x3, y3);
}

void Path::arcTo(float rx, float ry, float xAxisRotation, bool largeArcFlag, bool sweepFlag, float x, float y)
{
    plutovg_path_arc_to(ensure(), rx, ry, PLUTOVG_DEG2RAD(xAxisRotation), largeArcFlag, sweepFlag, x, y);
}

void Path::close()
{
    plutovg_path_close(ensure());
}

void Path::addEllipse(float cx, float cy, float rx, float ry)
{
    // Dashes start at the right and go clockwise.
    const auto kx = rx * PLUTOVG_KAPPA;
    const auto ky = ry * PLUTOVG_KAPPA;
    moveTo(cx + rx, cy);
    cubicTo(cx + rx, cy + ky, cx + kx, cy + ry, cx, cy + ry);
    cubicTo(cx - kx, cy + ry, cx - rx, cy + ky, cx - rx, cy);
    cubicTo(cx - rx, cy - ky, cx - kx, cy - ry, cx, cy - ry);
    cubicTo(cx + kx, cy - ry, cx + rx, cy - ky, cx + rx, cy);
    close();
}

float Path::length() const
{
    return m_data ? plutovg_path_length(m_data) : 0.f;
}

void Path::addRoundRect(float x, float y, float w, float h, float rx, float ry)
{
    rx = std::min(rx, w * 0.5f);
    ry = std::min(ry, h * 0.5f);
    if(!(rx > 0.f) || !(ry > 0.f)) {
        addRect(x, y, w, h);
        return;
    }

    // Dashes start where the specification says: at the top left, after the corner.
    const auto cx = rx * (1.f - PLUTOVG_KAPPA);
    const auto cy = ry * (1.f - PLUTOVG_KAPPA);
    const auto right = x + w;
    const auto bottom = y + h;
    moveTo(x + rx, y);
    lineTo(right - rx, y);
    cubicTo(right - cx, y, right, y + cy, right, y + ry);
    lineTo(right, bottom - ry);
    cubicTo(right, bottom - cy, right - cx, bottom, right - rx, bottom);
    lineTo(x + rx, bottom);
    cubicTo(x + cx, bottom, x, bottom - cy, x, bottom - ry);
    lineTo(x, y + ry);
    cubicTo(x, y + cy, x + cx, y, x + rx, y);
    close();
}

void Path::addRect(float x, float y, float w, float h)
{
    plutovg_path_add_rect(ensure(), x, y, w, h);
}

void Path::addEllipse(const Point& center, const Size& radii)
{
    addEllipse(center.x, center.y, radii.w, radii.h);
}

void Path::addRoundRect(const Rect& rect, const Size& radii)
{
    addRoundRect(rect.x, rect.y, rect.w, rect.h, radii.w, radii.h);
}

void Path::addRect(const Rect& rect)
{
    addRect(rect.x, rect.y, rect.w, rect.h);
}

void Path::addPath(const Path& path, const Transform& transform)
{
    if(!path.isNull()) {
        plutovg_path_add_path(ensure(), path.data(), &transform.matrix());
    }
}

void Path::reset()
{
    if(m_data == nullptr)
        return;
    if(isUnique()) {
        plutovg_path_reset(m_data);
    } else {
        plutovg_path_destroy(m_data);
        m_data = nullptr;
    }
}

Rect Path::boundingRect() const
{
    if(m_data == nullptr)
        return Rect::Empty;
    plutovg_rect_t extents;
    plutovg_path_extents(m_data, &extents, false);
    return extents;
}

bool Path::isEmpty() const
{
    if(m_data)
        return plutovg_path_get_elements(m_data, nullptr) == 0;
    return true;
}

bool Path::isUnique() const
{
    return plutovg_path_get_reference_count(m_data) == 1;
}

bool Path::parse(const char* data, size_t length)
{
    plutovg_path_reset(ensure());
    return plutovg_path_parse(m_data, data, length);
}

plutovg_path_t* Path::ensure()
{
    if(isNull()) {
        m_data = plutovg_path_create();
    } else if(!isUnique()) {
        plutovg_path_destroy(m_data);
        m_data = plutovg_path_clone(m_data);
    }

    return m_data;
}

PathIterator::PathIterator(const Path& path)
    : m_size(plutovg_path_get_elements(path.data(), &m_elements))
    , m_index(0)
{
}

PathCommand PathIterator::currentSegment(std::array<Point, 3>& points) const
{
    auto command = m_elements[m_index].header.command;
    switch(command) {
    case PLUTOVG_PATH_COMMAND_MOVE_TO:
        points[0] = m_elements[m_index + 1].point;
        break;
    case PLUTOVG_PATH_COMMAND_LINE_TO:
        points[0] = m_elements[m_index + 1].point;
        break;
    case PLUTOVG_PATH_COMMAND_CUBIC_TO:
        points[0] = m_elements[m_index + 1].point;
        points[1] = m_elements[m_index + 2].point;
        points[2] = m_elements[m_index + 3].point;
        break;
    case PLUTOVG_PATH_COMMAND_CLOSE:
        points[0] = m_elements[m_index + 1].point;
        break;
    }

    return PathCommand(command);
}

void PathIterator::next()
{
    m_index += m_elements[m_index].header.length;
}

FontFace::FontFace(plutovg_font_face_t* face)
    : m_face(plutovg_font_face_reference(face))
{
}

FontFace::FontFace(const void* data, size_t length, plutovg_destroy_func_t destroy_func, void* closure)
    : m_face(plutovg_font_face_load_from_data(data, length, 0, destroy_func, closure))
{
}

FontFace::FontFace(const char* filename)
    : m_face(plutovg_font_face_load_from_file(filename, 0))
{
}

FontFace::FontFace(const FontFace& face)
    : m_face(plutovg_font_face_reference(face.get()))
{
}

FontFace::FontFace(FontFace&& face)
    : m_face(face.release())
{
}

FontFace::~FontFace()
{
    plutovg_font_face_destroy(m_face);
}

FontFace& FontFace::operator=(const FontFace& face)
{
    FontFace(face).swap(*this);
    return *this;
}

FontFace& FontFace::operator=(FontFace&& face)
{
    FontFace(std::move(face)).swap(*this);
    return *this;
}

void FontFace::swap(FontFace& face)
{
    std::swap(m_face, face.m_face);
}

plutovg_font_face_t* FontFace::release()
{
    return std::exchange(m_face, nullptr);
}

bool FontFaceCache::addFontFace(const std::string& family, bool bold, bool italic, const FontFace& face)
{
    if(!face.isNull())
        plutovg_font_face_cache_add(m_cache, family.data(), bold, italic, face.get());
    return !face.isNull();
}

FontFace FontFaceCache::getFontFace(const std::string& family, float weight, bool italic) const
{
    const auto bold = weight > 500.f; // as Windows chooses them
    // The weights that are neither normal nor bold are in families of their own.
    static const struct { float weight; const char* suffix; } suffixes[] = {
        {100.f, " Thin"}, {200.f, " ExtraLight"}, {300.f, " Light"}, {500.f, " Medium"}, {600.f, " Semibold"}, {600.f, " SemiBold"}, {600.f, " Demi"}, {800.f, " ExtraBold"}, {900.f, " Black"}
    };

    auto find = [&](const std::string& name) {
        if(!name.empty() && std::abs(weight - 400.f) > 50.f && std::abs(weight - 700.f) > 49.f) {
            // The lighter ones come first for the light weights, and the bolder ones for the bold ones.
            plutovg_font_face_t* best = nullptr;
            auto distance = 1e4f;
            for(const auto& item : suffixes) {
                auto own = item.weight - weight;
                if(weight < 400.f)
                    own = own <= 0.f ? -own : own + 1000.f;
                else if(weight > 550.f)
                    own = own >= 0.f ? own : 1000.f - own;
                else
                    own = weight >= 500.f && own >= 0.f ? own : 1e4f;
                if(own >= distance || (weight > 550.f && own >= 1000.f))
                    continue;
                if(auto face = plutovg_font_face_cache_get(m_cache, (name + item.suffix).data(), false, italic)) {
                    best = face;
                    distance = own;
                }
            }

            if(best) {
                return FontFace(best);
            }
        }

        return FontFace(plutovg_font_face_cache_get(m_cache, name.data(), bold, italic));
    };

    if(auto face = find(family); !face.isNull())
        return face;

    static const struct {
        const char* generic;
        const char* fallback;
    } generic_fallbacks[] = {
#if defined(__linux__)
        {"sans-serif", "DejaVu Sans"},
        {"serif", "DejaVu Serif"},
        {"monospace", "DejaVu Sans Mono"},
#else
        {"serif", "Times New Roman"}, // the first one is used when no family is available, as browsers do
        {"sans-serif", "Arial"},
        {"monospace", "Consolas"},
        {"system-ui", "Segoe UI"},
        {"ui-sans-serif", "Segoe UI"},
        {"-apple-system", "Segoe UI"},
        {"BlinkMacSystemFont", "Segoe UI"},
        {"ui-monospace", "Consolas"},
        // Fonts of other systems and the ones with the same shapes here.
        {"Helvetica", "Arial"},
        {"Helvetica Neue", "Arial"},
        {"Liberation Sans", "Arial"},
        {"Nimbus Sans L", "Arial"},
        {"Sans", "Arial"},
        {"Times", "Times New Roman"},
        {"Liberation Serif", "Times New Roman"},
        {"Courier", "Courier New"},
        {"Liberation Mono", "Courier New"},
        {"Bitstream Vera Sans", "Verdana"},
        {"DejaVu Sans", "Verdana"},
#endif
        {"cursive", "Comic Sans MS"},
        {"fantasy", "Impact"}
    };

    for(auto value : generic_fallbacks) {
        if(value.generic == family || family.empty()) {
            return find(value.fallback);
        }
    }

    return FontFace();
}

FontFaceCache::FontFaceCache()
    : m_cache(plutovg_font_face_cache_create())
{
#ifndef LUNASVG_DISABLE_LOAD_SYSTEM_FONTS
    plutovg_font_face_cache_load_sys(m_cache);
#ifdef _WIN32
    // Fonts installed only for the current user.
    if(auto directory = std::getenv("LOCALAPPDATA")) {
        plutovg_font_face_cache_load_dir(m_cache, (std::string(directory) + "\\Microsoft\\Windows\\Fonts").data());
    }
#endif
#endif
}

FontFaceCache* fontFaceCache()
{
    static FontFaceCache cache;
    return &cache;
}

Font::Font(const FontFace& face, float size, std::shared_ptr<const FontSource> source)
    : m_face(face), m_size(size), m_source(std::move(source))
{
    if(m_size > 0.f && !m_face.isNull()) {
        plutovg_font_face_get_metrics(m_face.get(), m_size, &m_ascent, &m_descent, &m_lineGap, nullptr);
    }
}

float Font::xHeight() const
{
    plutovg_rect_t extents = {0};
    if(m_size > 0.f && !m_face.isNull())
        plutovg_font_face_get_glyph_metrics(m_face.get(), m_size, 'x', nullptr, nullptr, &extents);
    return extents.h;
}

float Font::digitWidth() const
{
    float advance = m_size / 2.f;
    if(m_size > 0.f && !m_face.isNull())
        plutovg_font_face_get_glyph_metrics(m_face.get(), m_size, '0', &advance, nullptr, nullptr);
    return advance;
}

float Font::normalLineHeight() const
{
    return std::round(m_ascent) + std::round(-m_descent) + std::max(0.f, std::round(m_lineGap));
}

Font Font::fontForCharacter(char32_t character, float weight, bool italic) const
{
    if(m_face.isNull() || character <= 0x20 || character == 0xA0 || plutovg_font_face_has_glyph(m_face.get(), character))
        return *this;
    // First the others of the list.
    if(m_source) {
        if(auto face = m_source->findFace(character); !face.isNull()) {
            return Font(face, m_size, m_source);
        }
    }

    // From the most general to the ones for a single script. In the Chinese characters the shapes are those of simplified Chinese,
    // unless there is something else in the text that tells its language.
    static const char* const families[] = {
        "Segoe UI", "Arial", "Microsoft YaHei", "Yu Gothic", "MS Gothic", "Malgun Gothic", "Microsoft JhengHei", "Nirmala UI", "Leelawadee UI",
        "Ebrima", "Gadugi", "Microsoft Himalaya", "Myanmar Text", "Mongolian Baiti", "Segoe UI Symbol", "Segoe UI Emoji", "Cambria Math",
        "Segoe UI Historic", "SimSun-ExtB"
    };

    // Many italic fonts lack the letters of other scripts that the upright one has.
    const auto find = [&](const char* family) {
        for(auto isItalic : {italic, false}) {
            auto face = fontFaceCache()->getFontFace(family, weight, isItalic);
            if(!face.isNull() && plutovg_font_face_has_glyph(face.get(), character)) {
                return Font(face, m_size);
            }
        }

        return Font();
    };

    // The ones that browsers use for some scripts and symbols, although there are others before that have them.
    static const struct { uint32_t first, last; const char* family; } preferred[] = {
        {0x530, 0x58F, "Sylfaen"}, {0x590, 0x6FF, "Times New Roman"}, {0x780, 0x7BF, "MV Boli"}, {0xE00, 0xE7F, "Tahoma"}, {0x10A0, 0x10FF, "Sylfaen"},
        {0x2190, 0x2BFF, "Segoe UI Symbol"}, {0xA980, 0xA9DF, "Javanese Text"}, {0x1F000, 0x1FAFF, "Segoe UI Symbol"}
    };

    for(const auto& range : preferred) {
        if(character < range.first || character > range.last)
            continue;
        if(auto font = find(range.family); !font.isNull()) {
            return font;
        }
    }

    for(auto family : families) {
        if(auto font = find(family); !font.isNull()) {
            return font;
        }
    }

    return *this;
}

std::shared_ptr<Canvas> Canvas::create(const Bitmap& bitmap)
{
    return std::shared_ptr<Canvas>(new Canvas(bitmap));
}

std::shared_ptr<Canvas> Canvas::create(float x, float y, float width, float height)
{
    constexpr int kMaxSize = 1 << 15;
    if(width <= 0 || height <= 0 || width >= kMaxSize || height >= kMaxSize)
        return std::shared_ptr<Canvas>(new Canvas(0, 0, 1, 1));
    auto l = static_cast<int>(std::floor(x));
    auto t = static_cast<int>(std::floor(y));
    auto r = static_cast<int>(std::ceil(x + width));
    auto b = static_cast<int>(std::ceil(y + height));
    return std::shared_ptr<Canvas>(new Canvas(l, t, r - l, b - t));
}

std::shared_ptr<Canvas> Canvas::create(const Rect& extents)
{
    return create(extents.x, extents.y, extents.w, extents.h);
}

void Canvas::setColor(const Color& color)
{
    setColor(color.redF(), color.greenF(), color.blueF(), color.alphaF());
}

void Canvas::setColor(float r, float g, float b, float a)
{
    plutovg_canvas_set_rgba(m_canvas, r, g, b, a);
}

// plutovg interpolates premultiplied colors and SVG the plain ones, which differ where color and opacity change at once.
// Steps in between bring one close to the other.
static GradientStops unpremultipliedStops(const GradientStops& stops)
{
    constexpr int kSteps = 32;
    GradientStops result;
    for(const auto& stop : stops) {
        if(!result.empty()) {
            const auto last = result.back();
            const auto& a = last.color;
            const auto& b = stop.color;
            if(a.a != b.a && (a.r != b.r || a.g != b.g || a.b != b.b) && stop.offset > last.offset) {
                for(int i = 1; i < kSteps; ++i) {
                    const auto t = static_cast<float>(i) / kSteps;
                    auto mix = [t](float from, float to) { return from + (to - from) * t; };
                    result.push_back({mix(last.offset, stop.offset), {mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b), mix(a.a, b.a)}});
                }
            }
        }

        result.push_back(stop);
    }

    return result;
}

void Canvas::setLinearGradient(float x1, float y1, float x2, float y2, SpreadMethod spread, const GradientStops& stops, const Transform& transform)
{
    const auto colors = unpremultipliedStops(stops);
    plutovg_canvas_set_linear_gradient(m_canvas, x1, y1, x2, y2, static_cast<plutovg_spread_method_t>(spread), colors.data(), colors.size(), &transform.matrix());
}

void Canvas::setRadialGradient(float cx, float cy, float r, float fx, float fy, float fr, SpreadMethod spread, const GradientStops& stops, const Transform& transform)
{
    const auto colors = unpremultipliedStops(stops);
    plutovg_canvas_set_radial_gradient(m_canvas, cx, cy, r, fx, fy, fr, static_cast<plutovg_spread_method_t>(spread), colors.data(), colors.size(), &transform.matrix());
}

void Canvas::setTexture(const Canvas& source, TextureType type, float opacity, const Transform& transform)
{
    plutovg_canvas_set_texture(m_canvas, source.surface(), static_cast<plutovg_texture_type_t>(type), opacity, &transform.matrix());
}

void Canvas::fillPath(const Path& path, FillRule fillRule, const Transform& transform)
{
    plutovg_canvas_set_matrix(m_canvas, &m_translation);
    plutovg_canvas_transform(m_canvas, &transform.matrix());
    plutovg_canvas_set_fill_rule(m_canvas, static_cast<plutovg_fill_rule_t>(fillRule));
    plutovg_canvas_set_operator(m_canvas, PLUTOVG_OPERATOR_SRC_OVER);
    plutovg_canvas_fill_path(m_canvas, path.data());
}

void Canvas::strokePath(const Path& path, const StrokeData& strokeData, const Transform& transform)
{
    plutovg_canvas_set_matrix(m_canvas, &m_translation);
    plutovg_canvas_transform(m_canvas, &transform.matrix());
    plutovg_canvas_set_line_width(m_canvas, strokeData.lineWidth());
    plutovg_canvas_set_miter_limit(m_canvas, strokeData.miterLimit());
    plutovg_canvas_set_line_cap(m_canvas, static_cast<plutovg_line_cap_t>(strokeData.lineCap()));
    plutovg_canvas_set_line_join(m_canvas, static_cast<plutovg_line_join_t>(strokeData.lineJoin()));
    plutovg_canvas_set_dash_offset(m_canvas, strokeData.dashOffset());
    plutovg_canvas_set_dash_array(m_canvas, strokeData.dashArray().data(), strokeData.dashArray().size());
    plutovg_canvas_set_operator(m_canvas, PLUTOVG_OPERATOR_SRC_OVER);
    plutovg_canvas_stroke_path(m_canvas, path.data());
}

// The outlines of the glyphs end where they start, but plutovg leaves them open: that corner would have caps, not a join.
void Canvas::clipPath(const Path& path, FillRule clipRule, const Transform& transform)
{
    plutovg_canvas_set_matrix(m_canvas, &m_translation);
    plutovg_canvas_transform(m_canvas, &transform.matrix());
    plutovg_canvas_set_fill_rule(m_canvas, static_cast<plutovg_fill_rule_t>(clipRule));
    plutovg_canvas_clip_path(m_canvas, path.data());
}

void Canvas::clipRect(const Rect& rect, FillRule clipRule, const Transform& transform)
{
    plutovg_canvas_set_matrix(m_canvas, &m_translation);
    plutovg_canvas_transform(m_canvas, &transform.matrix());
    plutovg_canvas_set_fill_rule(m_canvas, static_cast<plutovg_fill_rule_t>(clipRule));
    plutovg_canvas_clip_rect(m_canvas, rect.x, rect.y, rect.w, rect.h);
}

// Premultiplied pixels of a part of an image, reduced by whole factors: the average of every block.
static std::vector<uint32_t> reduceImage(const uint32_t* pixels, int stride, int width, int height, int factorX, int factorY)
{
    const auto columns = (width + factorX - 1) / factorX;
    const auto rows = (height + factorY - 1) / factorY;
    std::vector<uint32_t> result(static_cast<size_t>(columns) * rows);
    std::vector<uint64_t> sums(static_cast<size_t>(columns) * 4);
    for(int row = 0; row < rows; ++row) {
        std::fill(sums.begin(), sums.end(), 0);
        const auto top = row * factorY;
        const auto bottom = std::min(top + factorY, height);
        for(int y = top; y < bottom; ++y) {
            const auto line = pixels + static_cast<size_t>(y) * stride;
            for(int x = 0, column = 0, left = factorX; x < width; ++x) {
                const auto sum = sums.data() + static_cast<size_t>(column) * 4;
                for(int c = 0; c < 4; ++c)
                    sum[c] += (line[x] >> (c * 8)) & 0xFF;
                if(--left == 0) {
                    left = factorX;
                    ++column;
                }
            }
        }

        for(int column = 0; column < columns; ++column) {
            const auto count = static_cast<uint64_t>(std::min(factorX, width - column * factorX)) * (bottom - top);
            uint32_t pixel = 0;
            for(int c = 0; c < 4; ++c)
                pixel |= static_cast<uint32_t>((sums[static_cast<size_t>(column) * 4 + c] + count / 2) / count) << (c * 8);
            result[static_cast<size_t>(row) * columns + column] = pixel;
        }
    }

    return result;
}

// The textures of plutovg take the nearest pixel. This samples smoothly the part of the image that is visible.
void Canvas::drawSurface(const plutovg_surface_t* surface, const Rect& srcRect, const Rect& dstRect, const Transform& transform, float opacity)
{
    const auto left = std::max(0, static_cast<int>(std::floor(srcRect.x)));
    const auto top = std::max(0, static_cast<int>(std::floor(srcRect.y)));
    const auto width = std::min(plutovg_surface_get_width(surface), static_cast<int>(std::ceil(srcRect.right()))) - left;
    const auto height = std::min(plutovg_surface_get_height(surface), static_cast<int>(std::ceil(srcRect.bottom()))) - top;
    if(width <= 0 || height <= 0 || dstRect.isEmpty())
        return;
    auto visible = transform.mapRect(dstRect);
    visible.inflate(1.f);
    visible.intersect(extents());
    if(visible.isEmpty())
        return;
    auto sampled = Canvas::create(visible);

    auto toDevice = transform;
    toDevice.translate(dstRect.x, dstRect.y);
    toDevice.scale(dstRect.w / srcRect.w, dstRect.h / srcRect.h);
    toDevice.translate(left - srcRect.x, top - srcRect.y);
    if(!plutovg_matrix_invert(&toDevice.matrix(), nullptr))
        return;
    const auto stride = plutovg_surface_get_stride(surface) / 4;
    auto pixels = reinterpret_cast<const uint32_t*>(plutovg_surface_get_data(surface)) + static_cast<size_t>(top) * stride + left;
    auto lineStride = stride;
    auto columns = width;
    auto rows = height;
    auto factor = [](float scale, int size) {
        return scale > 0.f ? static_cast<int>(std::clamp(1.f / scale + 0.01f, 1.f, static_cast<float>(size))) : size;
    };

    const auto factorX = factor(toDevice.xScale(), width);
    const auto factorY = factor(toDevice.yScale(), height);
    std::vector<uint32_t> reduced;
    if(factorX > 1 || factorY > 1) {
        reduced = reduceImage(pixels, stride, width, height, factorX, factorY);
        pixels = reduced.data();
        columns = lineStride = (width + factorX - 1) / factorX;
        rows = (height + factorY - 1) / factorY;
    }

    const auto inverse = toDevice.inverse().matrix();
    auto target = reinterpret_cast<uint32_t*>(plutovg_surface_get_data(sampled->surface()));
    for(int y = 0; y < sampled->height(); ++y) {
        for(int x = 0; x < sampled->width(); ++x) {
            const auto dx = sampled->x() + x + 0.5f;
            const auto dy = sampled->y() + y + 0.5f;
            const auto sx = std::clamp((inverse.a * dx + inverse.c * dy + inverse.e) / factorX - 0.5f, 0.f, columns - 1.f);
            const auto sy = std::clamp((inverse.b * dx + inverse.d * dy + inverse.f) / factorY - 0.5f, 0.f, rows - 1.f);
            const auto x0 = static_cast<int>(sx);
            const auto y0 = static_cast<int>(sy);
            const auto x1 = std::min(x0 + 1, columns - 1);
            const auto y1 = std::min(y0 + 1, rows - 1);
            const auto fx = static_cast<uint32_t>((sx - x0) * 256.f + 0.5f);
            const auto fy = static_cast<uint32_t>((sy - y0) * 256.f + 0.5f);
            const auto upper = pixels + static_cast<size_t>(y0) * lineStride;
            const auto lower = pixels + static_cast<size_t>(y1) * lineStride;
            uint32_t pixel = 0;
            for(int shift = 0; shift < 32; shift += 8) {
                auto channel = [shift](uint32_t p) { return (p >> shift) & 0xFF; };
                const auto a = channel(upper[x0]) * (256 - fx) + channel(upper[x1]) * fx;
                const auto b = channel(lower[x0]) * (256 - fx) + channel(lower[x1]) * fx;
                pixel |= ((a * (256 - fy) + b * fy + 32768) >> 16) << shift;
            }

            *target++ = pixel;
        }
    }

    // The texture is already in device space, so the path is taken there too.
    plutovg_path_t* path = plutovg_path_create();
    plutovg_path_add_rect(path, dstRect.x, dstRect.y, dstRect.w, dstRect.h);
    plutovg_path_transform(path, &transform.matrix());
    plutovg_matrix_t matrix = { 1, 0, 0, 1, static_cast<float>(sampled->x()), static_cast<float>(sampled->y()) };
    plutovg_canvas_set_matrix(m_canvas, &m_translation);
    plutovg_canvas_set_fill_rule(m_canvas, PLUTOVG_FILL_RULE_NON_ZERO);
    plutovg_canvas_set_operator(m_canvas, PLUTOVG_OPERATOR_SRC_OVER);
    plutovg_canvas_set_texture(m_canvas, sampled->surface(), PLUTOVG_TEXTURE_TYPE_PLAIN, opacity, &matrix);
    plutovg_canvas_fill_path(m_canvas, path);
    plutovg_path_destroy(path);
}

void Canvas::drawImage(const Bitmap& image, const Rect& dstRect, const Rect& srcRect, const Transform& transform)
{
    drawSurface(image.surface(), srcRect, dstRect, transform, 1.f);
}

void Canvas::blendCanvas(const Canvas& canvas, const Transform& transform, float opacity)
{
    drawSurface(canvas.surface(), Rect(0, 0, canvas.width(), canvas.height()), canvas.extents(), transform, opacity);
}

void Canvas::blendCanvas(const Canvas& canvas, BlendMode blendMode, float opacity)
{
    plutovg_matrix_t matrix = { 1, 0, 0, 1, static_cast<float>(canvas.x()), static_cast<float>(canvas.y()) };
    plutovg_canvas_set_matrix(m_canvas, &m_translation);
    plutovg_canvas_set_operator(m_canvas, static_cast<plutovg_operator_t>(blendMode));
    plutovg_canvas_set_texture(m_canvas, canvas.surface(), PLUTOVG_TEXTURE_TYPE_PLAIN, opacity, &matrix);
    plutovg_canvas_paint(m_canvas);
}

void Canvas::save()
{
    plutovg_canvas_save(m_canvas);
}

void Canvas::restore()
{
    plutovg_canvas_restore(m_canvas);
}

int Canvas::width() const
{
    return plutovg_surface_get_width(m_surface);
}

int Canvas::height() const
{
    return plutovg_surface_get_height(m_surface);
}

void Canvas::convertToLuminanceMask(bool linear)
{
    double levels[256];
    for(int i = 0; i < 256; ++i)
        levels[i] = !linear ? i : i <= 10 ? i / 12.92 : 255. * std::pow((i / 255. + 0.055) / 1.055, 2.4);
    auto width = plutovg_surface_get_width(m_surface);
    auto height = plutovg_surface_get_height(m_surface);
    auto stride = plutovg_surface_get_stride(m_surface);
    auto data = plutovg_surface_get_data(m_surface);
    for(int y = 0; y < height; y++) {
        auto pixels = reinterpret_cast<uint32_t*>(data + stride * y);
        for(int x = 0; x < width; x++) {
            auto pixel = pixels[x];
            auto a = (pixel >> 24) & 0xFF;
            auto r = (pixel >> 16) & 0xFF;
            auto g = (pixel >> 8) & 0xFF;
            auto b = (pixel >> 0) & 0xFF;
            if(a) {
                r = (r * 255) / a;
                g = (g * 255) / a;
                b = (b * 255) / a;
            }

            auto l = levels[std::min(r, 255u)] * 0.2125 + levels[std::min(g, 255u)] * 0.7154 + levels[std::min(b, 255u)] * 0.0721;
            pixels[x] = static_cast<uint32_t>(l * (a / 255.0)) << 24;
        }
    }
}

Canvas::~Canvas()
{
    plutovg_canvas_destroy(m_canvas);
    plutovg_surface_destroy(m_surface);
}

Canvas::Canvas(const Bitmap& bitmap)
    : m_surface(plutovg_surface_reference(bitmap.surface()))
    , m_canvas(plutovg_canvas_create(m_surface))
    , m_translation({1, 0, 0, 1, 0, 0})
    , m_x(0), m_y(0)
{
}

Canvas::Canvas(int x, int y, int width, int height)
    : m_surface(plutovg_surface_create(width, height))
    , m_canvas(plutovg_canvas_create(m_surface))
    , m_translation({1, 0, 0, 1, -static_cast<float>(x), -static_cast<float>(y)})
    , m_x(x), m_y(y)
{
}

} // namespace lunasvg
