#include "svgfilterelement.h"
#include "svglayoutstate.h"
#include "svgparserutils.h"
#include "svgrenderstate.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>

namespace lunasvg {

namespace {

// Largest area filtered at full resolution. Beyond it the region is filtered smaller and enlarged.
constexpr float kMaxFilterPixels = 16.f * 1024.f * 1024.f;
constexpr float kMaxDeviation = 8192.f;
constexpr float kMaxReach = 32768.f;
constexpr int kMaxKernelCells = 4096;

struct IntRect {
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;

    int width() const { return x1 - x0; }
    int height() const { return y1 - y0; }
    bool isEmpty() const { return x1 <= x0 || y1 <= y0; }

    IntRect intersected(const IntRect& o) const
    {
        IntRect r{std::max(x0, o.x0), std::max(y0, o.y0), std::min(x1, o.x1), std::min(y1, o.y1)};
        return r.isEmpty() ? IntRect{} : r;
    }

    IntRect united(const IntRect& o) const
    {
        if(isEmpty()) return o;
        if(o.isEmpty()) return *this;
        return IntRect{std::min(x0, o.x0), std::min(y0, o.y0), std::max(x1, o.x1), std::max(y1, o.y1)};
    }

    IntRect moved(int dx, int dy) const { return IntRect{x0 + dx, y0 + dy, x1 + dx, y1 + dy}; }
    IntRect inflated(int dx, int dy) const { return isEmpty() ? *this : IntRect{x0 - dx, y0 - dy, x1 + dx, y1 + dy}; }
};

int toInt(float value)
{
    constexpr float kLimit = 1 << 28;
    if(!(value > -kLimit)) return -(1 << 28);
    if(value > kLimit) return 1 << 28;
    return static_cast<int>(value);
}

IntRect enclosingRect(const Rect& rect)
{
    // The tolerance keeps the rounding of the transform from adding a whole pixel.
    constexpr float kTolerance = 1.f / 256.f;
    if(!(rect.w > 0.f) || !(rect.h > 0.f))
        return IntRect{};
    return IntRect{
        toInt(std::floor(rect.x + kTolerance)),
        toInt(std::floor(rect.y + kTolerance)),
        toInt(std::ceil(rect.x + rect.w - kTolerance)),
        toInt(std::ceil(rect.y + rect.h - kTolerance))
    };
}

Rect toRect(const IntRect& r)
{
    return Rect(r.x0, r.y0, r.width(), r.height());
}

struct ColorTables {
    std::array<float, 256> toLinear;
    std::array<uint16_t, 256> toLinear16;
    std::array<uint8_t, 16385> toGamma;

    ColorTables()
    {
        for(int i = 0; i < 256; ++i) {
            auto c = i / 255.0;
            auto l = c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
            toLinear[i] = static_cast<float>(l);
            toLinear16[i] = static_cast<uint16_t>(l * 65535.0 + 0.5);
        }

        for(int i = 0; i <= 16384; ++i) {
            auto l = i / 16384.0;
            auto c = l <= 0.0031308 ? l * 12.92 : 1.055 * std::pow(l, 1.0 / 2.4) - 0.055;
            toGamma[i] = static_cast<uint8_t>(c * 255.0 + 0.5);
        }
    }
};

const ColorTables& colorTables()
{
    static const ColorTables tables;
    return tables;
}

// Premultiplied components in the working color space.
struct Pixel {
    float r;
    float g;
    float b;
    float a;
};

inline float clampUnit(float value)
{
    return value > 0.f ? (value < 1.f ? value : 1.f) : 0.f;
}

inline uint32_t packPixel(uint32_t a, uint32_t r, uint32_t g, uint32_t b)
{
    return a << 24 | r << 16 | g << 8 | b;
}

inline uint32_t div255(uint32_t x)
{
    x += 128;
    return (x + (x >> 8)) >> 8;
}

inline Pixel loadPixel(uint32_t p, bool linear, const ColorTables& tables)
{
    constexpr float k = 1.f / 255.f;
    auto a = p >> 24;
    if(!linear || (p & 0xFFFFFF) == 0)
        return Pixel{((p >> 16) & 0xFF) * k, ((p >> 8) & 0xFF) * k, (p & 0xFF) * k, a * k};
    if(a == 255)
        return Pixel{tables.toLinear[(p >> 16) & 0xFF], tables.toLinear[(p >> 8) & 0xFF], tables.toLinear[p & 0xFF], 1.f};
    auto unpremultiply = [a](uint32_t c) { return std::min(255u, (c * 255 + a / 2) / a); };
    auto alpha = a * k;
    return Pixel{
        tables.toLinear[unpremultiply((p >> 16) & 0xFF)] * alpha,
        tables.toLinear[unpremultiply((p >> 8) & 0xFF)] * alpha,
        tables.toLinear[unpremultiply(p & 0xFF)] * alpha,
        alpha
    };
}

inline uint32_t storePixel(const Pixel& p, bool linear, const ColorTables& tables)
{
    auto alpha = clampUnit(p.a);
    auto a = static_cast<uint32_t>(alpha * 255.f + 0.5f);
    if(a == 0)
        return 0;
    if(!linear) {
        auto pack = [a](float c) { return std::min(a, static_cast<uint32_t>(clampUnit(c) * 255.f + 0.5f)); };
        return packPixel(a, pack(p.r), pack(p.g), pack(p.b));
    }

    auto scale = 16384.f / alpha;
    auto pack = [&](float c) {
        auto index = c * scale;
        if(!(index > 0.f)) return 0u;
        return div255(tables.toGamma[index < 16384.f ? static_cast<int>(index + 0.5f) : 16384] * a);
    };

    return packPixel(a, pack(p.r), pack(p.g), pack(p.b));
}

} // namespace

// Premultiplied sRGB pixels of an area of the canvas being filtered; everything outside of the area is transparent.
struct FilterImage {
    IntRect area;
    IntRect subregion;
    bool solid = false;
    bool alphaOnly = false;
    uint32_t color = 0;
    const uint32_t* pixels = nullptr;
    int stride = 0;
    std::vector<uint32_t> storage;

    uint32_t* row(int y) { return storage.data() + static_cast<size_t>(y - area.y0) * stride; }

    uint32_t pixel(int x, int y) const
    {
        if(x < area.x0 || x >= area.x1 || y < area.y0 || y >= area.y1)
            return 0;
        if(solid)
            return color;
        auto p = pixels[static_cast<ptrdiff_t>(y - area.y0) * stride + (x - area.x0)];
        return alphaOnly ? p & 0xFF000000 : p;
    }

    void load(int y, int x0, int x1, uint32_t* out) const
    {
        auto from = std::clamp(area.x0, x0, x1);
        auto to = std::clamp(area.x1, from, x1);
        if(y < area.y0 || y >= area.y1)
            to = from = x0;
        std::fill(out, out + (from - x0), 0u);
        if(solid) {
            std::fill(out + (from - x0), out + (to - x0), color);
        } else if(to > from) {
            auto src = pixels + static_cast<ptrdiff_t>(y - area.y0) * stride + (from - area.x0);
            auto dst = out + (from - x0);
            if(alphaOnly) {
                for(int i = 0; i < to - from; ++i) dst[i] = src[i] & 0xFF000000;
            } else {
                std::memcpy(dst, src, static_cast<size_t>(to - from) * 4);
            }
        }

        std::fill(out + (to - x0), out + (x1 - x0), 0u);
    }
};

struct FilterContext {
    const SVGRenderState* state = nullptr;
    Transform transform;
    float xScale = 1.f;
    float yScale = 1.f;
    // Origin of the positions of the lights and units of the lengths of the primitives, in user space.
    Point origin;
    float xUnit = 1.f;
    float yUnit = 1.f;
    Rect userSubregion;
    IntRect canvas;
    // Subregion before and after being cut by the filter region.
    IntRect wholeSubregion;
    IntRect subregion;
};

namespace {

std::shared_ptr<FilterImage> createImage(const FilterContext& context, const IntRect& area)
{
    auto image = std::make_shared<FilterImage>();
    image->subregion = context.wholeSubregion;
    image->area = area.intersected(context.subregion).intersected(context.canvas);
    image->stride = image->area.width();
    image->storage.resize(static_cast<size_t>(image->area.width()) * image->area.height());
    image->pixels = image->storage.data();
    return image;
}

std::shared_ptr<FilterImage> createSolid(const FilterContext& context, uint32_t color)
{
    auto image = std::make_shared<FilterImage>();
    image->subregion = context.wholeSubregion;
    image->solid = true;
    image->color = color;
    if(color >> 24)
        image->area = context.subregion.intersected(context.canvas);
    return image;
}

// Calls callback(input pixels..., output) for every row of the area.
template<typename Callback>
FilterImagePtr mapRows(const FilterContext& context, const IntRect& area, const std::vector<FilterImagePtr>& inputs, Callback callback)
{
    auto image = createImage(context, area);
    const auto width = image->area.width();
    std::vector<std::vector<uint32_t>> rows(inputs.size(), std::vector<uint32_t>(width));
    for(int y = image->area.y0; y < image->area.y1; ++y) {
        for(size_t i = 0; i < inputs.size(); ++i)
            inputs[i]->load(y, image->area.x0, image->area.x1, rows[i].data());
        callback(rows, image->row(y), width);
    }

    return image;
}

uint32_t premultiplied(const Color& color)
{
    uint32_t a = color.alpha();
    return packPixel(a, div255(color.red() * a), div255(color.green() * a), div255(color.blue() * a));
}

// Gaussian blur of a line of premultiplied pixels. As the specification suggests, three box blurs replace the gaussian
// from a deviation of 2 on.
class LineBlur {
public:
    explicit LineBlur(float deviation)
    {
        deviation = std::min(deviation, kMaxDeviation);
        if(!(deviation > 0.f))
            return;
        if(deviation < 2.f) {
            m_reach = std::max(1, static_cast<int>(std::ceil(deviation * 3.f)));
            m_weights.resize(m_reach + 1);
            auto sum = 0.f;
            for(int i = 0; i <= m_reach; ++i) {
                m_weights[i] = std::exp(-0.5f * i * i / (deviation * deviation));
                sum += i ? 2.f * m_weights[i] : m_weights[i];
            }

            for(auto& weight : m_weights)
                weight /= sum;
            return;
        }

        m_size = static_cast<int>(deviation * 3.f * std::sqrt(2.f * 3.14159265f) / 4.f + 0.5f);
        m_reach = 3 * (m_size / 2) + 1;
    }

    bool isIdentity() const { return m_reach == 0; }
    int reach() const { return m_reach; }

    // in holds inSize pixels, the first at position 0. out receives the positions [from, to).
    void run(const uint16_t* in, int inSize, uint16_t* out, int from, int to)
    {
        if(m_reach == 0) {
            for(int i = from; i < to; ++i) {
                if(i >= 0 && i < inSize) {
                    std::memcpy(out + (i - from) * 4, in + i * 4, 8);
                } else {
                    std::memset(out + (i - from) * 4, 0, 8);
                }
            }

            return;
        }

        if(m_size == 0) {
            convolve(in, inSize, out, from, to);
            return;
        }

        const auto padded = static_cast<size_t>(inSize) + 2 * static_cast<size_t>(m_reach);
        m_a.assign(padded * 4, 0);
        m_b.resize(padded * 4);
        std::memcpy(m_a.data() + static_cast<size_t>(m_reach) * 4, in, static_cast<size_t>(inSize) * 8);
        const auto half = m_size / 2;
        if(m_size % 2) {
            box(m_a, m_b, half, half);
            box(m_b, m_a, half, half);
            box(m_a, m_b, half, half);
        } else {
            box(m_a, m_b, half, half - 1);
            box(m_b, m_a, half - 1, half);
            box(m_a, m_b, half, half);
        }

        const auto last = inSize + m_reach;
        for(int i = from; i < to; ++i) {
            if(i >= -m_reach && i < last) {
                std::memcpy(out + (i - from) * 4, m_b.data() + (static_cast<size_t>(i) + m_reach) * 4, 8);
            } else {
                std::memset(out + (i - from) * 4, 0, 8);
            }
        }
    }

private:
    void convolve(const uint16_t* in, int inSize, uint16_t* out, int from, int to) const
    {
        for(int i = from; i < to; ++i) {
            float sum[4] = {0.5f, 0.5f, 0.5f, 0.5f};
            const auto first = std::max(-m_reach, -i);
            const auto last = std::min(m_reach, inSize - 1 - i);
            for(int k = first; k <= last; ++k) {
                const auto weight = m_weights[std::abs(k)];
                const auto src = in + static_cast<ptrdiff_t>(i + k) * 4;
                for(int c = 0; c < 4; ++c) {
                    sum[c] += src[c] * weight;
                }
            }

            for(int c = 0; c < 4; ++c) {
                out[static_cast<ptrdiff_t>(i - from) * 4 + c] = static_cast<uint16_t>(std::min(sum[c], 65535.f));
            }
        }
    }

    // Average of [i - left, i + right]; outside of the buffer there is only transparency.
    static void box(const std::vector<uint16_t>& in, std::vector<uint16_t>& out, int left, int right)
    {
        const auto count = static_cast<int>(in.size() / 4);
        const auto scale = 1.f / (left + right + 1);
        int32_t sum[4] = {0, 0, 0, 0};
        for(int i = 0; i < std::min(right, count); ++i) {
            for(int c = 0; c < 4; ++c) {
                sum[c] += in[static_cast<size_t>(i) * 4 + c];
            }
        }

        for(int i = 0; i < count; ++i) {
            if(i + right < count) {
                const auto src = in.data() + static_cast<size_t>(i + right) * 4;
                for(int c = 0; c < 4; ++c) {
                    sum[c] += src[c];
                }
            }

            auto dst = out.data() + static_cast<size_t>(i) * 4;
            for(int c = 0; c < 4; ++c)
                dst[c] = static_cast<uint16_t>(static_cast<int32_t>(sum[c] * scale + 0.5f));
            if(i - left >= 0) {
                const auto src = in.data() + static_cast<size_t>(i - left) * 4;
                for(int c = 0; c < 4; ++c) {
                    sum[c] -= src[c];
                }
            }
        }
    }

    int m_reach = 0;
    int m_size = 0;
    std::vector<float> m_weights;
    std::vector<uint16_t> m_a;
    std::vector<uint16_t> m_b;
};

void widenPixels(const uint32_t* in, uint16_t* out, int count, bool linear)
{
    const auto& tables = colorTables();
    for(int i = 0; i < count; ++i, out += 4) {
        const auto p = in[i];
        const auto a = p >> 24;
        const uint32_t c[3] = {(p >> 16) & 0xFF, (p >> 8) & 0xFF, p & 0xFF};
        out[3] = static_cast<uint16_t>(a * 257);
        if(!linear || (p & 0xFFFFFF) == 0) {
            for(int k = 0; k < 3; ++k)
                out[k] = static_cast<uint16_t>(c[k] * 257);
        } else if(a == 255) {
            for(int k = 0; k < 3; ++k)
                out[k] = tables.toLinear16[c[k]];
        } else {
            for(int k = 0; k < 3; ++k) {
                out[k] = static_cast<uint16_t>((tables.toLinear16[std::min(255u, (c[k] * 255 + a / 2) / a)] * a + 127) / 255);
            }
        }
    }
}

uint32_t narrowPixel(const uint16_t* in, bool linear, const ColorTables& tables)
{
    if(in[3] < 128)
        return 0;
    if(!linear || (in[0] | in[1] | in[2]) == 0) {
        auto narrow = [](uint32_t c) { return (c * 255 + 32767) / 65535; };
        const auto a = narrow(in[3]);
        return packPixel(a, std::min(a, narrow(in[0])), std::min(a, narrow(in[1])), std::min(a, narrow(in[2])));
    }

    constexpr float k = 1.f / 65535.f;
    return storePixel(Pixel{in[0] * k, in[1] * k, in[2] * k, in[3] * k}, true, tables);
}

FilterImagePtr blurImage(const FilterContext& context, const FilterImagePtr& input, float deviationX, float deviationY, bool linear);

// A wide blur leaves nothing sharp, so it can be computed on a smaller image and enlarged.
FilterImagePtr blurReduced(const FilterContext& context, const FilterImagePtr& input, float deviationX, float deviationY, bool linear, int factor)
{
    auto floorDiv = [factor](int value) { return value >= 0 ? value / factor : -((-value + factor - 1) / factor); };
    auto reduceRect = [&](const IntRect& r) { return r.isEmpty() ? r : IntRect{floorDiv(r.x0), floorDiv(r.y0), floorDiv(r.x1 - 1) + 1, floorDiv(r.y1 - 1) + 1}; };
    const LineBlur horizontal(deviationX);
    const LineBlur vertical(deviationY);
    auto image = createImage(context, input->area.inflated(horizontal.reach() + factor, vertical.reach() + factor));
    if(image->area.isEmpty())
        return image;

    // The working color space, stored with the sRGB curve, as everywhere else.
    const auto& tables = colorTables();
    FilterContext smallContext = context;
    smallContext.canvas = smallContext.subregion = smallContext.wholeSubregion = reduceRect(input->area);
    auto small = createImage(smallContext, smallContext.canvas);
    std::vector<uint32_t> line(input->area.width());
    std::vector<float> sums;
    const auto scale = 1.f / (static_cast<float>(factor) * factor);
    for(int y = small->area.y0; y < small->area.y1; ++y) {
        sums.assign(static_cast<size_t>(small->area.width()) * 4, 0.f);
        const auto bottom = std::min((y + 1) * factor, input->area.y1);
        for(int row = std::max(y * factor, input->area.y0); row < bottom; ++row) {
            input->load(row, input->area.x0, input->area.x1, line.data());
            for(int x = 0; x < input->area.width();) {
                const auto column = floorDiv(input->area.x0 + x);
                const auto end = std::min(input->area.width(), (column + 1) * factor - input->area.x0);
                const auto sum = sums.data() + static_cast<size_t>(column - small->area.x0) * 4;
                for(; x < end; ++x) {
                    if(line[x]) {
                        const auto p = loadPixel(line[x], linear, tables);
                        sum[0] += p.r;
                        sum[1] += p.g;
                        sum[2] += p.b;
                        sum[3] += p.a;
                    }
                }
            }
        }

        auto out = small->row(y);
        for(int x = 0; x < small->area.width(); ++x) {
            const auto sum = sums.data() + static_cast<size_t>(x) * 4;
            out[x] = storePixel(Pixel{sum[0] * scale, sum[1] * scale, sum[2] * scale, sum[3] * scale}, linear, tables);
        }
    }

    smallContext.canvas = smallContext.subregion = smallContext.wholeSubregion = reduceRect(image->area).inflated(1, 1);
    const auto blurred = blurImage(smallContext, small, deviationX / factor, deviationY / factor, linear);
    const auto wide = smallContext.canvas;
    const auto columns = wide.width();
    std::vector<uint32_t> source(columns);
    std::array<std::vector<Pixel>, 2> lines;
    std::array<int, 2> loaded = {wide.y0 - 1, wide.y0 - 1};
    auto lineAt = [&](int y) -> const std::vector<Pixel>& {
        const auto index = static_cast<size_t>(y & 1);
        if(loaded[index] != y) {
            loaded[index] = y;
            lines[index].resize(columns);
            blurred->load(y, wide.x0, wide.x1, source.data());
            for(int i = 0; i < columns; ++i) {
                lines[index][i] = loadPixel(source[i], linear, tables);
            }
        }

        return lines[index];
    };

    auto mix = [](const Pixel& a, const Pixel& b, float t) {
        return Pixel{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
    };

    for(int y = image->area.y0; y < image->area.y1; ++y) {
        const auto sy = (y + 0.5f) / factor - 0.5f;
        const auto y0 = static_cast<int>(std::floor(sy));
        const auto& upper = lineAt(y0);
        const auto& lower = lineAt(y0 + 1);
        auto out = image->row(y);
        for(int x = image->area.x0; x < image->area.x1; ++x) {
            const auto sx = (x + 0.5f) / factor - 0.5f;
            const auto x0 = static_cast<int>(std::floor(sx));
            const auto i = x0 - wide.x0;
            *out++ = storePixel(mix(mix(upper[i], upper[i + 1], sx - x0), mix(lower[i], lower[i + 1], sx - x0), sy - y0), linear, tables);
        }
    }

    return image;
}

FilterImagePtr blurImage(const FilterContext& context, const FilterImagePtr& input, float deviationX, float deviationY, bool linear)
{
    constexpr float kEnoughDeviation = 24.f;
    if(const auto factor = static_cast<int>(std::min(deviationX, deviationY) / kEnoughDeviation); factor > 1)
        return blurReduced(context, input, deviationX, deviationY, linear, factor);
    LineBlur horizontal(deviationX);
    LineBlur vertical(deviationY);
    if(horizontal.isIdentity() && vertical.isIdentity())
        return mapRows(context, input->area, {input}, [](auto& rows, uint32_t* out, int width) {
            std::copy_n(rows[0].data(), width, out);
        });

    auto image = createImage(context, input->area.inflated(horizontal.reach(), vertical.reach()));
    if(image->area.isEmpty())
        return image;

    // The first pass leaves its rows transposed, so the second one also runs along the memory.
    constexpr int kBatch = 8;
    const auto& tables = colorTables();
    const auto& in = input->area;
    const auto& out = image->area;
    const auto columns = static_cast<size_t>(out.width());
    const auto rows = static_cast<size_t>(in.height());
    std::vector<uint16_t> transposed(columns * rows * 4);
    std::vector<uint32_t> source(in.width());
    std::vector<uint16_t> wide(static_cast<size_t>(in.width()) * 4);
    std::vector<uint16_t> lines(columns * 4 * kBatch);
    for(size_t y = 0; y < rows; y += kBatch) {
        const auto count = std::min<size_t>(kBatch, rows - y);
        for(size_t i = 0; i < count; ++i) {
            input->load(in.y0 + static_cast<int>(y + i), in.x0, in.x1, source.data());
            widenPixels(source.data(), wide.data(), in.width(), linear);
            horizontal.run(wide.data(), in.width(), lines.data() + i * columns * 4, out.x0 - in.x0, out.x1 - in.x0);
        }

        for(size_t x = 0; x < columns; ++x) {
            for(size_t i = 0; i < count; ++i) {
                std::memcpy(transposed.data() + (x * rows + y + i) * 4, lines.data() + (i * columns + x) * 4, 8);
            }
        }
    }

    const auto height = static_cast<size_t>(out.height());
    lines.resize(height * 4 * kBatch);
    for(size_t x = 0; x < columns; x += kBatch) {
        const auto count = std::min<size_t>(kBatch, columns - x);
        for(size_t i = 0; i < count; ++i)
            vertical.run(transposed.data() + (x + i) * rows * 4, in.height(), lines.data() + i * height * 4, out.y0 - in.y0, out.y1 - in.y0);
        for(size_t y = 0; y < height; ++y) {
            auto dst = image->storage.data() + y * columns + x;
            for(size_t i = 0; i < count; ++i) {
                dst[i] = narrowPixel(lines.data() + (i * height + y) * 4, linear, tables);
            }
        }
    }

    return image;
}

FilterImagePtr canvasBlur(const Canvas& source, const Rect& visible, float deviationX, float deviationY)
{
    auto image = std::make_shared<FilterImage>();
    image->area = IntRect{source.x(), source.y(), source.x() + source.width(), source.y() + source.height()};
    image->pixels = reinterpret_cast<const uint32_t*>(plutovg_surface_get_data(source.surface()));
    image->stride = plutovg_surface_get_stride(source.surface()) / 4;
    FilterContext context;
    context.canvas = context.subregion = context.wholeSubregion = enclosingRect(visible);
    return blurImage(context, image, deviationX, deviationY, false);
}

FilterImagePtr offsetImage(const FilterContext& context, const FilterImagePtr& input, float dx, float dy)
{
    dx = std::clamp(dx, -kMaxReach, kMaxReach);
    dy = std::clamp(dy, -kMaxReach, kMaxReach);
    if(!(dx == dx) || !(dy == dy))
        dx = dy = 0.f;
    const auto x = static_cast<int>(std::floor(dx + 1.f / 512.f));
    const auto y = static_cast<int>(std::floor(dy + 1.f / 512.f));
    const auto fx = std::max(0, static_cast<int>((dx - x) * 256.f + 0.5f));
    const auto fy = std::max(0, static_cast<int>((dy - y) * 256.f + 0.5f));
    auto area = input->area.moved(x, y);
    if(fx) area.x1 += 1;
    if(fy) area.y1 += 1;
    if(input->area.isEmpty())
        area = IntRect{};
    auto image = createImage(context, area);
    const auto width = image->area.width();
    std::vector<uint32_t> above(width + 1);
    std::vector<uint32_t> below(width + 1);
    for(int row = image->area.y0; row < image->area.y1; ++row) {
        const auto left = image->area.x0 - x - 1;
        input->load(row - y, left, left + width + 1, below.data());
        if(fy)
            input->load(row - y - 1, left, left + width + 1, above.data());
        auto out = image->row(row);
        if(!fx && !fy) {
            std::copy_n(below.data() + 1, width, out);
            continue;
        }

        for(int i = 0; i < width; ++i) {
            uint32_t result = 0;
            for(int shift = 0; shift < 32; shift += 8) {
                auto channel = [shift](uint32_t p) { return (p >> shift) & 0xFF; };
                auto bottom = channel(below[i + 1]) * (256 - fx) + channel(below[i]) * fx;
                auto top = fy ? channel(above[i + 1]) * (256 - fx) + channel(above[i]) * fx : 0;
                result |= ((bottom * (256 - fy) + top * fy + 32768) >> 16) << shift;
            }

            out[i] = result;
        }
    }

    return image;
}

FilterImagePtr mergeImages(const FilterContext& context, const std::vector<FilterImagePtr>& inputs, bool linear)
{
    IntRect area;
    for(const auto& input : inputs)
        area = area.united(input->area);
    const auto& tables = colorTables();
    return mapRows(context, area, inputs, [&](auto& rows, uint32_t* out, int width) {
        for(int x = 0; x < width; ++x) {
            // Everything below the last opaque pixel is hidden, and the pixels that stay alone keep their exact value.
            auto first = rows.size();
            size_t visible = 0;
            while(first > 0) {
                const auto a = rows[--first][x] >> 24;
                if(a) ++visible;
                if(a == 255) break;
            }

            uint32_t result = 0;
            if(visible == 1) {
                for(auto i = first; i < rows.size(); ++i)
                    result |= rows[i][x];
            } else if(visible > 1) {
                Pixel sum{0.f, 0.f, 0.f, 0.f};
                for(auto i = first; i < rows.size(); ++i) {
                    const auto p = loadPixel(rows[i][x], linear, tables);
                    const auto rest = 1.f - p.a;
                    sum = Pixel{p.r + sum.r * rest, p.g + sum.g * rest, p.b + sum.b * rest, p.a + sum.a * rest};
                }

                result = storePixel(sum, linear, tables);
            }

            out[x] = result;
        }
    });
}

bool startsWith(const std::string& value, const char* prefix)
{
    return value.compare(0, std::strlen(prefix), prefix) == 0;
}

} // namespace

SVGFilterChildElement::SVGFilterChildElement(Document* document, ElementID id)
    : SVGElement(document, id)
{
}

SVGFilterPrimitiveElement::SVGFilterPrimitiveElement(Document* document, ElementID id)
    : SVGElement(document, id)
    , m_x(PropertyID::X, LengthDirection::Horizontal, LengthNegativeMode::Allow, 0.f, LengthUnits::Percent)
    , m_y(PropertyID::Y, LengthDirection::Vertical, LengthNegativeMode::Allow, 0.f, LengthUnits::Percent)
    , m_width(PropertyID::Width, LengthDirection::Horizontal, LengthNegativeMode::Allow, 100.f, LengthUnits::Percent)
    , m_height(PropertyID::Height, LengthDirection::Vertical, LengthNegativeMode::Allow, 100.f, LengthUnits::Percent)
{
    addProperty(m_x);
    addProperty(m_y);
    addProperty(m_width);
    addProperty(m_height);
}

void SVGFilterPrimitiveElement::layoutElement(const SVGLayoutState& state)
{
    SVGElement::layoutElement(state);
    m_floodColor = state.flood_color().colorWithAlpha(state.flood_opacity());
    m_lightingColor = state.lighting_color();
    m_linear = state.color_interpolation_filters_linear();
}

void SVGFilterPrimitiveElement::parseAttribute(PropertyID id, const std::string& value)
{
    if(id == PropertyID::Href && this->id() == ElementID::FeImage) {
        m_image = value.empty() || value.front() == '#' ? Bitmap() : loadImageResource(value);
    } else {
        SVGElement::parseAttribute(id, value);
    }
}

std::vector<float> SVGFilterPrimitiveElement::numbers(PropertyID id) const
{
    std::vector<float> values;
    std::string_view input(getAttribute(id));
    stripLeadingAndTrailingSpaces(input);
    float value;
    while(!input.empty() && parseNumber(input, value)) {
        values.push_back(value);
        skipOptionalSpacesOrComma(input);
    }

    // With something else, such as a percentage, the attribute is wrong.
    if(!input.empty())
        values.clear();
    return values;
}

float SVGFilterPrimitiveElement::number(PropertyID id, float defaultValue) const
{
    auto values = numbers(id);
    return values.empty() ? defaultValue : values.front();
}

std::vector<std::string> SVGFilterPrimitiveElement::inputNames() const
{
    switch(id()) {
    case ElementID::FeFlood:
    case ElementID::FeImage:
    case ElementID::FeTurbulence:
        return {};
    case ElementID::FeBlend:
    case ElementID::FeComposite:
    case ElementID::FeDisplacementMap:
        return {getAttribute(PropertyID::In), getAttribute(PropertyID::In2)};
    case ElementID::FeMerge: {
        std::vector<std::string> names;
        for(const auto& child : children()) {
            auto element = toSVGElement(child);
            if(element && element->id() == ElementID::FeMergeNode) {
                names.push_back(element->getAttribute(PropertyID::In));
            }
        }

        return names;
    } default:
        return {getAttribute(PropertyID::In)};
    }
}

Rect SVGFilterPrimitiveElement::subregion(const Rect& filterRegion, const Rect& bbox, Units primitiveUnits) const
{
    auto region = filterRegion;
    LengthContext lengthContext(this, primitiveUnits);
    const auto useBox = primitiveUnits == Units::ObjectBoundingBox;
    if(hasAttribute(PropertyID::X))
        region.x = useBox ? bbox.x + lengthContext.valueForLength(m_x) * bbox.w : lengthContext.valueForLength(m_x);
    if(hasAttribute(PropertyID::Y))
        region.y = useBox ? bbox.y + lengthContext.valueForLength(m_y) * bbox.h : lengthContext.valueForLength(m_y);
    if(hasAttribute(PropertyID::Width))
        region.w = lengthContext.valueForLength(m_width) * (useBox ? bbox.w : 1.f);
    if(hasAttribute(PropertyID::Height))
        region.h = lengthContext.valueForLength(m_height) * (useBox ? bbox.h : 1.f);
    region.w = std::max(0.f, region.w); // a negative one leaves nothing
    region.h = std::max(0.f, region.h);
    return region;
}

static std::pair<float, float> pairOf(const std::vector<float>& values, float defaultValue)
{
    if(values.empty() || values.size() > 2)
        return {defaultValue, defaultValue};
    return {values.front(), values.size() > 1 ? values[1] : values.front()};
}

static std::pair<float, float> blurDeviation(const std::vector<float>& values, float defaultValue, const FilterContext& context)
{
    auto [x, y] = pairOf(values, defaultValue);
    if(!(x >= 0.f) || !(y >= 0.f))
        return {0.f, 0.f};
    return {std::min(kMaxDeviation, x * context.xUnit * context.xScale), std::min(kMaxDeviation, y * context.yUnit * context.yScale)};
}

static Point deviceVector(const FilterContext& context, float x, float y)
{
    const auto& m = context.transform.matrix();
    x *= context.xUnit;
    y *= context.yUnit;
    return Point(m.a * x + m.c * y, m.b * x + m.d * y);
}

float SVGFilterPrimitiveElement::reach(const FilterContext& context) const
{
    auto offset = [&](float defaultValue) {
        auto delta = deviceVector(context, number(PropertyID::Dx, defaultValue), number(PropertyID::Dy, defaultValue));
        return std::max(std::abs(delta.x), std::abs(delta.y)) + 1.f;
    };

    auto blur = [&](float defaultValue) {
        auto [x, y] = blurDeviation(numbers(PropertyID::StdDeviation), defaultValue, context);
        return static_cast<float>(std::max(LineBlur(x).reach(), LineBlur(y).reach()));
    };

    switch(id()) {
    case ElementID::FeGaussianBlur:
        return blur(0.f);
    case ElementID::FeOffset:
        return offset(0.f);
    case ElementID::FeDropShadow:
        return offset(2.f) + blur(2.f);
    case ElementID::FeMorphology: {
        auto [x, y] = pairOf(numbers(PropertyID::Radius), 0.f);
        return std::max(std::abs(x * context.xUnit * context.xScale), std::abs(y * context.yUnit * context.yScale)) + 1.f;
    } case ElementID::FeConvolveMatrix: {
        auto [x, y] = pairOf(numbers(PropertyID::Order), 3.f);
        return std::max(std::abs(x), std::abs(y)) + 1.f;
    } case ElementID::FeDisplacementMap: {
        auto scale = std::abs(number(PropertyID::Scale, 0.f));
        return scale * 0.5f * std::max(context.xUnit * context.xScale, context.yUnit * context.yScale) + 1.f;
    } case ElementID::FeDiffuseLighting:
    case ElementID::FeSpecularLighting:
        return 1.f;
    case ElementID::FeTile:
        return -1.f;
    default:
        return 0.f;
    }
}

bool SVGFilterPrimitiveElement::worksInAnySpace() const
{
    switch(id()) {
    case ElementID::FeOffset:
    case ElementID::FeMerge:
    case ElementID::FeBlend:
    case ElementID::FeComposite:
    case ElementID::FeColorMatrix:
    case ElementID::FeComponentTransfer:
        return !hasAttribute(PropertyID::X) && !hasAttribute(PropertyID::Y) && !hasAttribute(PropertyID::Width) && !hasAttribute(PropertyID::Height);
    default:
        return false;
    }
}

bool SVGFilterPrimitiveElement::dependsOnEdges() const
{
    return id() == ElementID::FeConvolveMatrix || id() == ElementID::FeDiffuseLighting || id() == ElementID::FeSpecularLighting;
}

FilterImagePtr SVGFilterPrimitiveElement::apply(const FilterContext& context, const std::vector<FilterImagePtr>& inputs) const
{
    switch(id()) {
    case ElementID::FeGaussianBlur:
        return applyBlur(context, inputs[0]);
    case ElementID::FeDropShadow:
        return applyDropShadow(context, inputs[0]);
    case ElementID::FeOffset:
        return applyOffset(context, inputs[0]);
    case ElementID::FeFlood:
        return applyFlood(context);
    case ElementID::FeMerge:
        return applyMerge(context, inputs);
    case ElementID::FeBlend:
        return applyBlend(context, inputs[0], inputs[1]);
    case ElementID::FeComposite:
        return applyComposite(context, inputs[0], inputs[1]);
    case ElementID::FeColorMatrix:
        return applyColorMatrix(context, inputs[0]);
    case ElementID::FeComponentTransfer:
        return applyComponentTransfer(context, inputs[0]);
    case ElementID::FeMorphology:
        return applyMorphology(context, inputs[0]);
    case ElementID::FeTile:
        return applyTile(context, inputs[0]);
    case ElementID::FeTurbulence:
        return applyTurbulence(context);
    case ElementID::FeConvolveMatrix:
        return applyConvolveMatrix(context, inputs[0]);
    case ElementID::FeDisplacementMap:
        return applyDisplacementMap(context, inputs[0], inputs[1]);
    case ElementID::FeDiffuseLighting:
    case ElementID::FeSpecularLighting:
        return applyLighting(context, inputs[0]);
    case ElementID::FeImage:
        return applyImage(context);
    default:
        return createSolid(context, 0);
    }
}

FilterImagePtr SVGFilterPrimitiveElement::applyBlur(const FilterContext& context, const FilterImagePtr& input) const
{
    auto [x, y] = blurDeviation(numbers(PropertyID::StdDeviation), 0.f, context);
    return blurImage(context, input, x, y, m_linear);
}

FilterImagePtr SVGFilterPrimitiveElement::applyDropShadow(const FilterContext& context, const FilterImagePtr& input) const
{
    auto [x, y] = blurDeviation(numbers(PropertyID::StdDeviation), 2.f, context);
    auto delta = deviceVector(context, number(PropertyID::Dx, 2.f), number(PropertyID::Dy, 2.f));

    auto alpha = std::make_shared<FilterImage>(*input);
    if(!alpha->storage.empty())
        alpha->pixels = alpha->storage.data();
    alpha->alphaOnly = true;
    if(alpha->solid)
        alpha->color &= 0xFF000000;

    // The subregion only cuts the result, not the steps in between.
    auto inner = context;
    inner.subregion = context.canvas;
    inner.wholeSubregion = context.canvas;
    auto shadow = blurImage(inner, alpha, x, y, false);
    alpha.reset();
    shadow = offsetImage(inner, shadow, delta.x, delta.y);
    const auto color = premultiplied(m_floodColor);
    shadow = mapRows(inner, shadow->area, {shadow}, [color](auto& rows, uint32_t* out, int width) {
        for(int i = 0; i < width; ++i) {
            const auto a = rows[0][i] >> 24;
            out[i] = packPixel(div255((color >> 24) * a), div255(((color >> 16) & 0xFF) * a), div255(((color >> 8) & 0xFF) * a), div255((color & 0xFF) * a));
        }
    });

    return mergeImages(context, {shadow, input}, m_linear);
}

FilterImagePtr SVGFilterPrimitiveElement::applyOffset(const FilterContext& context, const FilterImagePtr& input) const
{
    auto delta = deviceVector(context, number(PropertyID::Dx, 0.f), number(PropertyID::Dy, 0.f));
    return offsetImage(context, input, delta.x, delta.y);
}

FilterImagePtr SVGFilterPrimitiveElement::applyFlood(const FilterContext& context) const
{
    return createSolid(context, premultiplied(m_floodColor));
}

FilterImagePtr SVGFilterPrimitiveElement::applyMerge(const FilterContext& context, const std::vector<FilterImagePtr>& inputs) const
{
    if(inputs.empty())
        return createSolid(context, 0);
    return mergeImages(context, inputs, m_linear);
}

namespace {

enum class FilterBlend {
    Normal, Multiply, Screen, Darken, Lighten, Overlay, ColorDodge, ColorBurn, HardLight, SoftLight, Difference, Exclusion,
    Hue, Saturation, Color, Luminosity
};

FilterBlend parseBlend(const std::string& value)
{
    static const std::pair<const char*, FilterBlend> entries[] = {
        {"multiply", FilterBlend::Multiply}, {"screen", FilterBlend::Screen}, {"darken", FilterBlend::Darken},
        {"lighten", FilterBlend::Lighten}, {"overlay", FilterBlend::Overlay}, {"color-dodge", FilterBlend::ColorDodge},
        {"color-burn", FilterBlend::ColorBurn}, {"hard-light", FilterBlend::HardLight}, {"soft-light", FilterBlend::SoftLight},
        {"difference", FilterBlend::Difference}, {"exclusion", FilterBlend::Exclusion}, {"hue", FilterBlend::Hue},
        {"saturation", FilterBlend::Saturation}, {"color", FilterBlend::Color}, {"luminosity", FilterBlend::Luminosity}
    };

    for(const auto& entry : entries) {
        if(value == entry.first) {
            return entry.second;
        }
    }

    return FilterBlend::Normal;
}

// Unpremultiplied backdrop and source.
float blendChannel(FilterBlend mode, float b, float s)
{
    switch(mode) {
    case FilterBlend::Multiply:
        return b * s;
    case FilterBlend::Screen:
        return b + s - b * s;
    case FilterBlend::Darken:
        return std::min(b, s);
    case FilterBlend::Lighten:
        return std::max(b, s);
    case FilterBlend::Overlay:
        return blendChannel(FilterBlend::HardLight, s, b);
    case FilterBlend::ColorDodge:
        return b <= 0.f ? 0.f : s >= 1.f ? 1.f : std::min(1.f, b / (1.f - s));
    case FilterBlend::ColorBurn:
        return b >= 1.f ? 1.f : s <= 0.f ? 0.f : 1.f - std::min(1.f, (1.f - b) / s);
    case FilterBlend::HardLight:
        return s <= 0.5f ? b * 2.f * s : b + (2.f * s - 1.f) - b * (2.f * s - 1.f);
    case FilterBlend::SoftLight: {
        if(s <= 0.5f)
            return b - (1.f - 2.f * s) * b * (1.f - b);
        auto d = b <= 0.25f ? ((16.f * b - 12.f) * b + 4.f) * b : std::sqrt(b);
        return b + (2.f * s - 1.f) * (d - b);
    } case FilterBlend::Difference:
        return std::abs(b - s);
    case FilterBlend::Exclusion:
        return b + s - 2.f * b * s;
    default:
        return s;
    }
}

struct Rgb {
    float r;
    float g;
    float b;
};

float luminosity(const Rgb& c) { return 0.3f * c.r + 0.59f * c.g + 0.11f * c.b; }
float saturation(const Rgb& c) { return std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b}); }

Rgb setLuminosity(Rgb c, float l)
{
    auto d = l - luminosity(c);
    c = Rgb{c.r + d, c.g + d, c.b + d};
    auto low = std::min({c.r, c.g, c.b});
    auto high = std::max({c.r, c.g, c.b});
    auto apply = [&](float k) { c = Rgb{l + (c.r - l) * k, l + (c.g - l) * k, l + (c.b - l) * k}; };
    if(low < 0.f && l > low)
        apply(l / (l - low));
    if(high > 1.f && high > l)
        apply((1.f - l) / (high - l));
    return c;
}

Rgb setSaturation(const Rgb& c, float s)
{
    auto low = std::min({c.r, c.g, c.b});
    auto range = saturation(c);
    if(!(range > 0.f))
        return Rgb{0.f, 0.f, 0.f};
    auto k = s / range;
    return Rgb{(c.r - low) * k, (c.g - low) * k, (c.b - low) * k};
}

Rgb blendColor(FilterBlend mode, const Rgb& b, const Rgb& s)
{
    switch(mode) {
    case FilterBlend::Hue:
        return setLuminosity(setSaturation(s, saturation(b)), luminosity(b));
    case FilterBlend::Saturation:
        return setLuminosity(setSaturation(b, saturation(s)), luminosity(b));
    case FilterBlend::Color:
        return setLuminosity(s, luminosity(b));
    case FilterBlend::Luminosity:
        return setLuminosity(b, luminosity(s));
    default:
        return Rgb{blendChannel(mode, b.r, s.r), blendChannel(mode, b.g, s.g), blendChannel(mode, b.b, s.b)};
    }
}

Rgb unpremultiplied(const Pixel& p)
{
    if(!(p.a > 0.f))
        return Rgb{0.f, 0.f, 0.f};
    auto k = 1.f / p.a;
    return Rgb{std::min(1.f, p.r * k), std::min(1.f, p.g * k), std::min(1.f, p.b * k)};
}

} // namespace

FilterImagePtr SVGFilterPrimitiveElement::applyBlend(const FilterContext& context, const FilterImagePtr& top, const FilterImagePtr& bottom) const
{
    const auto mode = parseBlend(getAttribute(PropertyID::Mode));
    if(mode == FilterBlend::Normal)
        return mergeImages(context, {bottom, top}, m_linear);
    const auto& tables = colorTables();
    return mapRows(context, top->area.united(bottom->area), {top, bottom}, [&](auto& rows, uint32_t* out, int width) {
        for(int i = 0; i < width; ++i) {
            const auto source = rows[0][i];
            const auto backdrop = rows[1][i];
            if((source >> 24) == 0 || (backdrop >> 24) == 0) {
                out[i] = source | backdrop;
                continue;
            }

            const auto s = loadPixel(source, m_linear, tables);
            const auto b = loadPixel(backdrop, m_linear, tables);
            const auto mixed = blendColor(mode, unpremultiplied(b), unpremultiplied(s));
            const auto both = s.a * b.a;
            const Pixel result = {
                s.r * (1.f - b.a) + b.r * (1.f - s.a) + mixed.r * both,
                s.g * (1.f - b.a) + b.g * (1.f - s.a) + mixed.g * both,
                s.b * (1.f - b.a) + b.b * (1.f - s.a) + mixed.b * both,
                s.a + b.a - both
            };

            out[i] = storePixel(result, m_linear, tables);
        }
    });
}

std::shared_ptr<Canvas> blurCanvas(const Canvas& source, const Rect& visible, float deviationX, float deviationY)
{
    const auto image = canvasBlur(source, visible, deviationX, deviationY);
    if(image->area.isEmpty())
        return nullptr;
    auto canvas = Canvas::create(toRect(image->area));
    if(canvas->width() != image->area.width() || canvas->height() != image->area.height())
        return nullptr;
    const auto stride = plutovg_surface_get_stride(canvas->surface());
    for(int y = 0; y < canvas->height(); ++y)
        image->load(image->area.y0 + y, image->area.x0, image->area.x1, reinterpret_cast<uint32_t*>(plutovg_surface_get_data(canvas->surface()) + static_cast<size_t>(y) * stride));
    return canvas;
}

void mixWithBackdrop(Canvas& source, const Canvas& backdrop, const std::string& name)
{
    const auto mode = parseBlend(name);
    const auto isSum = name == "plus-lighter";
    if(mode == FilterBlend::Normal && !isSum)
        return;
    const auto& tables = colorTables();
    const auto x0 = std::max(source.x(), backdrop.x());
    const auto y0 = std::max(source.y(), backdrop.y());
    const auto x1 = std::min(source.x() + source.width(), backdrop.x() + backdrop.width());
    const auto y1 = std::min(source.y() + source.height(), backdrop.y() + backdrop.height());
    auto row = [](const Canvas& canvas, int x, int y) {
        return reinterpret_cast<uint32_t*>(plutovg_surface_get_data(canvas.surface())
            + static_cast<size_t>(y - canvas.y()) * plutovg_surface_get_stride(canvas.surface())) + (x - canvas.x());
    };

    for(int y = y0; y < y1; ++y) {
        const auto pixels = row(source, x0, y);
        const auto behind = row(backdrop, x0, y);
        for(int i = 0; i < x1 - x0; ++i) {
            if((pixels[i] >> 24) == 0 || (behind[i] >> 24) == 0)
                continue;
            const auto s = loadPixel(pixels[i], false, tables);
            const auto b = loadPixel(behind[i], false, tables);
            if(isSum) {
                // What, once it is drawn over the backdrop, gives the sum of both.
                const auto a = b.a < 1.f ? (std::min(s.a + b.a, 1.f) - b.a) / (1.f - b.a) : 1.f;
                auto sum = [a](float x, float y) { return std::min(x + y, 1.f) - y * (1.f - a); };
                pixels[i] = storePixel(Pixel{sum(s.r, b.r), sum(s.g, b.g), sum(s.b, b.b), a}, false, tables);
                continue;
            }

            const auto mixed = blendColor(mode, unpremultiplied(b), unpremultiplied(s));
            const auto both = s.a * b.a;
            const Pixel result = {
                s.r * (1.f - b.a) + mixed.r * both, s.g * (1.f - b.a) + mixed.g * both, s.b * (1.f - b.a) + mixed.b * both, s.a
            };

            pixels[i] = storePixel(result, false, tables);
        }
    }
}

FilterImagePtr SVGFilterPrimitiveElement::applyComposite(const FilterContext& context, const FilterImagePtr& in1, const FilterImagePtr& in2) const
{
    const auto& name = getAttribute(PropertyID::Operator);
    const auto& tables = colorTables();
    if(name == "arithmetic") {
        const auto k1 = number(PropertyID::K1, 0.f);
        const auto k2 = number(PropertyID::K2, 0.f);
        const auto k3 = number(PropertyID::K3, 0.f);
        const auto k4 = number(PropertyID::K4, 0.f);
        auto area = in1->area.united(in2->area);
        if(k4 > 0.f)
            area = context.subregion;
        return mapRows(context, area, {in1, in2}, [&](auto& rows, uint32_t* out, int width) {
            for(int i = 0; i < width; ++i) {
                const auto a = loadPixel(rows[0][i], m_linear, tables);
                const auto b = loadPixel(rows[1][i], m_linear, tables);
                auto mix = [&](float x, float y) { return clampUnit(k1 * x * y + k2 * x + k3 * y + k4); };
                Pixel result = {mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b), mix(a.a, b.a)};
                result.r = std::min(result.r, result.a);
                result.g = std::min(result.g, result.a);
                result.b = std::min(result.b, result.a);
                out[i] = storePixel(result, m_linear, tables);
            }
        });
    }

    // The operators that only scale one of the inputs give the same result in any color space.
    if(name == "in" || name == "out") {
        const auto out_ = name == "out";
        return mapRows(context, in1->area, {in1, in2}, [out_](auto& rows, uint32_t* out, int width) {
            for(int i = 0; i < width; ++i) {
                const auto p = rows[0][i];
                const auto a = out_ ? 255 - (rows[1][i] >> 24) : rows[1][i] >> 24;
                out[i] = packPixel(div255((p >> 24) * a), div255(((p >> 16) & 0xFF) * a), div255(((p >> 8) & 0xFF) * a), div255((p & 0xFF) * a));
            }
        });
    }

    if(name == "atop" || name == "xor") {
        const auto isAtop = name == "atop";
        const auto area = isAtop ? in2->area : in1->area.united(in2->area);
        return mapRows(context, area, {in1, in2}, [&](auto& rows, uint32_t* out, int width) {
            for(int i = 0; i < width; ++i) {
                const auto a = loadPixel(rows[0][i], m_linear, tables);
                const auto b = loadPixel(rows[1][i], m_linear, tables);
                const auto fa = isAtop ? b.a : 1.f - b.a;
                const auto fb = 1.f - a.a;
                out[i] = storePixel(Pixel{a.r * fa + b.r * fb, a.g * fa + b.g * fb, a.b * fa + b.b * fb, a.a * fa + b.a * fb}, m_linear, tables);
            }
        });
    }

    if(name == "lighter") {
        return mapRows(context, in1->area.united(in2->area), {in1, in2}, [&](auto& rows, uint32_t* out, int width) {
            for(int i = 0; i < width; ++i) {
                const auto a = loadPixel(rows[0][i], m_linear, tables);
                const auto b = loadPixel(rows[1][i], m_linear, tables);
                out[i] = storePixel(Pixel{a.r + b.r, a.g + b.g, a.b + b.b, a.a + b.a}, m_linear, tables);
            }
        });
    }

    return mergeImages(context, {in2, in1}, m_linear);
}

FilterImagePtr SVGFilterPrimitiveElement::applyColorMatrix(const FilterContext& context, const FilterImagePtr& input) const
{
    std::array<float, 20> m = {
        1.f, 0.f, 0.f, 0.f, 0.f,
        0.f, 1.f, 0.f, 0.f, 0.f,
        0.f, 0.f, 1.f, 0.f, 0.f,
        0.f, 0.f, 0.f, 1.f, 0.f
    };

    const auto& type = getAttribute(PropertyID::Type);
    const auto values = numbers(PropertyID::Values);
    if(type == "saturate") {
        const auto s = values.empty() ? 1.f : values.front();
        m = {
            0.213f + 0.787f * s, 0.715f - 0.715f * s, 0.072f - 0.072f * s, 0.f, 0.f,
            0.213f - 0.213f * s, 0.715f + 0.285f * s, 0.072f - 0.072f * s, 0.f, 0.f,
            0.213f - 0.213f * s, 0.715f - 0.715f * s, 0.072f + 0.928f * s, 0.f, 0.f,
            0.f, 0.f, 0.f, 1.f, 0.f
        };
    } else if(type == "hueRotate") {
        const auto angle = (values.empty() ? 0.f : values.front()) * 3.14159265f / 180.f;
        const auto c = std::cos(angle);
        const auto s = std::sin(angle);
        m = {
            0.213f + c * 0.787f - s * 0.213f, 0.715f - c * 0.715f - s * 0.715f, 0.072f - c * 0.072f + s * 0.928f, 0.f, 0.f,
            0.213f - c * 0.213f + s * 0.143f, 0.715f + c * 0.285f + s * 0.140f, 0.072f - c * 0.072f - s * 0.283f, 0.f, 0.f,
            0.213f - c * 0.213f - s * 0.787f, 0.715f - c * 0.715f + s * 0.715f, 0.072f + c * 0.928f + s * 0.072f, 0.f, 0.f,
            0.f, 0.f, 0.f, 1.f, 0.f
        };
    } else if(type == "luminanceToAlpha") {
        m = {
            0.f, 0.f, 0.f, 0.f, 0.f,
            0.f, 0.f, 0.f, 0.f, 0.f,
            0.f, 0.f, 0.f, 0.f, 0.f,
            0.2125f, 0.7154f, 0.0721f, 0.f, 0.f
        };
    } else if(values.size() == 20) {
        std::copy(values.begin(), values.end(), m.begin());
    }

    const auto& tables = colorTables();
    const auto area = m[19] > 0.f ? context.subregion : input->area;
    return mapRows(context, area, {input}, [&](auto& rows, uint32_t* out, int width) {
        // Flat areas are common, and all of their pixels give the same result.
        auto lastInput = ~rows[0][0];
        uint32_t lastOutput = 0;
        for(int i = 0; i < width; ++i) {
            if(rows[0][i] != lastInput) {
                lastInput = rows[0][i];
                const auto p = loadPixel(lastInput, m_linear, tables);
                const auto c = unpremultiplied(p);
                auto mix = [&](int row) {
                    return clampUnit(m[row] * c.r + m[row + 1] * c.g + m[row + 2] * c.b + m[row + 3] * p.a + m[row + 4]);
                };

                const auto a = mix(15);
                lastOutput = storePixel(Pixel{mix(0) * a, mix(5) * a, mix(10) * a, a}, m_linear, tables);
            }

            out[i] = lastOutput;
        }
    });
}

FilterImagePtr SVGFilterPrimitiveElement::applyComponentTransfer(const FilterContext& context, const FilterImagePtr& input) const
{
    // 255 divides the number of steps, so the 8-bit values fall exactly on one.
    static constexpr int kSteps = 255 * 16;
    std::array<std::vector<float>, 4> functions;
    for(const auto& child : children()) {
        auto element = toSVGElement(child);
        if(element == nullptr)
            continue;
        size_t channel = 0;
        switch(element->id()) {
        case ElementID::FeFuncR: channel = 0; break;
        case ElementID::FeFuncG: channel = 1; break;
        case ElementID::FeFuncB: channel = 2; break;
        case ElementID::FeFuncA: channel = 3; break;
        default: continue;
        }

        auto list = [element](PropertyID id) {
            std::vector<float> values;
            std::string_view text(element->getAttribute(id));
            stripLeadingAndTrailingSpaces(text);
            float value;
            while(!text.empty() && parseNumber(text, value)) {
                values.push_back(value);
                skipOptionalSpacesOrComma(text);
            }

            return values;
        };

        auto single = [&list](PropertyID id, float defaultValue) {
            auto values = list(id);
            return values.empty() ? defaultValue : values.front();
        };

        const auto& type = element->getAttribute(PropertyID::Type);
        const auto table = list(PropertyID::TableValues);
        const auto slope = single(PropertyID::Slope, 1.f);
        const auto intercept = single(PropertyID::Intercept, 0.f);
        const auto amplitude = single(PropertyID::Amplitude, 1.f);
        const auto exponent = single(PropertyID::Exponent, 1.f);
        const auto offset = single(PropertyID::Offset, 0.f);

        auto& function = functions[channel];
        function.assign(kSteps + 1, 0.f);
        for(int i = 0; i <= kSteps; ++i) {
            const auto c = static_cast<float>(i) / kSteps;
            auto result = c;
            if(type == "table" && !table.empty()) {
                const auto n = static_cast<int>(table.size()) - 1;
                const auto k = std::min(static_cast<int>(c * n), n);
                result = k >= n ? table[n] : table[k] + (c * n - k) * (table[k + 1] - table[k]);
            } else if(type == "discrete" && !table.empty()) {
                const auto n = static_cast<int>(table.size());
                result = table[std::min(static_cast<int>(c * n), n - 1)];
            } else if(type == "linear") {
                result = slope * c + intercept;
            } else if(type == "gamma") {
                result = amplitude * std::pow(c, exponent) + offset;
            }

            function[i] = clampUnit(result);
        }
    }

    auto transfer = [&functions](size_t channel, float value) {
        const auto& function = functions[channel];
        return function.empty() ? value : function[static_cast<size_t>(clampUnit(value) * kSteps + 0.5f)];
    };

    const auto& tables = colorTables();
    const auto area = transfer(3, 0.f) > 0.f ? context.subregion : input->area;
    return mapRows(context, area, {input}, [&](auto& rows, uint32_t* out, int width) {
        auto lastInput = ~rows[0][0];
        uint32_t lastOutput = 0;
        for(int i = 0; i < width; ++i) {
            if(rows[0][i] != lastInput) {
                lastInput = rows[0][i];
                const auto p = loadPixel(lastInput, m_linear, tables);
                const auto c = unpremultiplied(p);
                const auto a = transfer(3, p.a);
                lastOutput = storePixel(Pixel{transfer(0, c.r) * a, transfer(1, c.g) * a, transfer(2, c.b) * a, a}, m_linear, tables);
            }

            out[i] = lastOutput;
        }
    });
}

namespace {

inline uint32_t extremePixel(uint32_t a, uint32_t b, bool dilate)
{
    uint32_t result = 0;
    for(int shift = 0; shift < 32; shift += 8) {
        const auto x = (a >> shift) & 0xFF;
        const auto y = (b >> shift) & 0xFF;
        result |= (dilate ? std::max(x, y) : std::min(x, y)) << shift;
    }

    return result;
}

// Premultiplied linear components, written with the sRGB curve so that 8 bits are enough. The curve keeps the order, which
// is all that an extreme needs.
void encodeLinear(uint32_t* pixels, size_t count, bool back)
{
    const auto& tables = colorTables();
    for(size_t i = 0; i < count; ++i) {
        const auto p = pixels[i];
        const auto a = p >> 24;
        if(a == 0 || a == 255 || (p & 0xFFFFFF) == 0)
            continue;
        if(back) {
            const auto alpha = a / 255.f;
            const Pixel linear{tables.toLinear[(p >> 16) & 0xFF], tables.toLinear[(p >> 8) & 0xFF], tables.toLinear[p & 0xFF], alpha};
            pixels[i] = storePixel(linear, true, tables);
        } else {
            const auto linear = loadPixel(p, true, tables);
            auto encode = [&](float c) { return static_cast<uint32_t>(tables.toGamma[static_cast<int>(clampUnit(c) * 16384.f + 0.5f)]); };
            pixels[i] = packPixel(a, encode(linear.r), encode(linear.g), encode(linear.b));
        }
    }
}

// Extreme of every window of 2 * radius + 1 pixels, whose cost does not depend on the radius (van Herk).
void morphLine(const uint32_t* in, uint32_t* out, int count, int radius, bool dilate, std::vector<uint32_t>& forward, std::vector<uint32_t>& backward)
{
    const auto window = 2 * radius + 1;
    const auto padded = (count + 2 * radius + window - 1) / window * window;
    forward.resize(padded);
    backward.resize(padded);
    auto at = [&](int i) { return i < 0 || i >= count ? 0u : in[i]; };
    for(int i = 0; i < padded; ++i)
        forward[i] = i % window == 0 ? at(i - radius) : extremePixel(forward[i - 1], at(i - radius), dilate);
    for(int i = padded - 1; i >= 0; --i)
        backward[i] = i % window == window - 1 ? at(i - radius) : extremePixel(backward[i + 1], at(i - radius), dilate);
    for(int i = 0; i < count; ++i) {
        out[i] = extremePixel(backward[i], forward[i + window - 1], dilate);
    }
}

} // namespace

FilterImagePtr SVGFilterPrimitiveElement::applyMorphology(const FilterContext& context, const FilterImagePtr& input) const
{
    auto [x, y] = pairOf(numbers(PropertyID::Radius), 0.f);
    const auto dilate = getAttribute(PropertyID::Operator) == "dilate";
    auto toRadius = [](float value) { return std::min(8192, static_cast<int>(std::clamp(value, 0.f, kMaxReach) + 0.5f)); };
    const auto rx = toRadius(x * context.xUnit * context.xScale);
    const auto ry = toRadius(y * context.yUnit * context.yScale);

    // A radius of zero, or a negative one, turns the primitive off.
    if(!(x >= 0.f) || !(y >= 0.f) || (rx == 0 && ry == 0)) {
        return mapRows(context, input->area, {input}, [](auto& rows, uint32_t* out, int width) {
            std::copy_n(rows[0].data(), width, out);
        });
    }

    auto image = createImage(context, dilate ? input->area.inflated(rx, ry) : input->area);
    if(image->area.isEmpty())
        return image;
    const auto source = input->area.united(image->area).intersected(image->area.inflated(rx, ry));
    const auto columns = image->area.width();
    const auto rows = source.height();
    std::vector<uint32_t> forward, backward;
    std::vector<uint32_t> line(source.width());
    std::vector<uint32_t> result(std::max(source.width(), rows));
    std::vector<uint32_t> transposed(static_cast<size_t>(columns) * rows);
    for(int row = 0; row < rows; ++row) {
        input->load(source.y0 + row, source.x0, source.x1, line.data());
        if(m_linear)
            encodeLinear(line.data(), line.size(), false);
        morphLine(line.data(), result.data(), source.width(), rx, dilate, forward, backward);
        for(int column = 0; column < columns; ++column) {
            transposed[static_cast<size_t>(column) * rows + row] = result[column + image->area.x0 - source.x0];
        }
    }

    for(int column = 0; column < columns; ++column) {
        morphLine(transposed.data() + static_cast<size_t>(column) * rows, result.data(), rows, ry, dilate, forward, backward);
        for(int row = 0; row < image->area.height(); ++row) {
            image->storage[static_cast<size_t>(row) * columns + column] = result[row + image->area.y0 - source.y0];
        }
    }

    if(m_linear)
        encodeLinear(image->storage.data(), image->storage.size(), true);

    return image;
}

FilterImagePtr SVGFilterPrimitiveElement::applyTile(const FilterContext& context, const FilterImagePtr& input) const
{
    const auto tile = input->subregion;
    if(tile.isEmpty())
        return createSolid(context, 0);
    auto image = createImage(context, context.subregion);
    auto wrap = [](int value, int from, int size) {
        const auto rest = (value - from) % size;
        return from + (rest < 0 ? rest + size : rest);
    };

    for(int y = image->area.y0; y < image->area.y1; ++y) {
        const auto sourceY = wrap(y, tile.y0, tile.height());
        auto out = image->row(y);
        for(int x = image->area.x0; x < image->area.x1;) {
            const auto sourceX = wrap(x, tile.x0, tile.width());
            const auto count = std::min(tile.x1 - sourceX, image->area.x1 - x);
            input->load(sourceY, sourceX, sourceX + count, out);
            out += count;
            x += count;
        }
    }

    return image;
}

namespace {

// Noise of the reference implementation of the specification, with its random generator, so that a seed gives the same
// drawing everywhere.
class Turbulence {
public:
    explicit Turbulence(float seedValue)
    {
        auto seed = static_cast<long long>(std::clamp(seedValue, -2147483647.f, 2147483520.f));
        if(seed <= 0) seed = -(seed % (kModulus - 1)) + 1;
        if(seed > kModulus - 1) seed = kModulus - 1;
        auto random = [&seed] {
            seed = 16807 * (seed % 127773) - 2836 * (seed / 127773);
            if(seed <= 0) seed += kModulus;
            return seed;
        };

        for(int k = 0; k < 4; ++k) {
            for(int i = 0; i < kSize; ++i) {
                m_lattice[i] = i;
                double v[2];
                for(auto& component : v)
                    component = static_cast<double>(random() % (kSize + kSize) - kSize) / kSize;
                const auto length = std::sqrt(v[0] * v[0] + v[1] * v[1]);
                for(int j = 0; j < 2; ++j) {
                    m_gradient[i][j][k] = length > 0.0 ? static_cast<float>(v[j] / length) : 0.f;
                }
            }
        }

        for(int i = kSize - 1; i > 0; --i)
            std::swap(m_lattice[i], m_lattice[random() % kSize]);
        for(int i = 0; i < kSize + 2; ++i) {
            m_lattice[kSize + i] = m_lattice[i];
            std::memcpy(m_gradient[kSize + i], m_gradient[i], sizeof(m_gradient[i]));
        }
    }

    struct Stitch {
        int width;
        int height;
        int wrapX;
        int wrapY;
    };

    void noise(double x, double y, const Stitch* stitch, float out[4]) const
    {
        const auto tx = x + kOffset;
        const auto ty = y + kOffset;
        auto bx0 = toLattice(tx);
        auto by0 = toLattice(ty);
        auto bx1 = bx0 + 1;
        auto by1 = by0 + 1;
        const auto rx0 = static_cast<float>(tx - std::floor(tx));
        const auto ry0 = static_cast<float>(ty - std::floor(ty));
        const auto rx1 = rx0 - 1.f;
        const auto ry1 = ry0 - 1.f;
        if(stitch) {
            if(bx0 >= stitch->wrapX) bx0 -= stitch->width;
            if(bx1 >= stitch->wrapX) bx1 -= stitch->width;
            if(by0 >= stitch->wrapY) by0 -= stitch->height;
            if(by1 >= stitch->wrapY) by1 -= stitch->height;
        }

        const auto i = m_lattice[bx0 & kMask];
        const auto j = m_lattice[bx1 & kMask];
        const auto& g00 = m_gradient[m_lattice[i + (by0 & kMask)]];
        const auto& g10 = m_gradient[m_lattice[j + (by0 & kMask)]];
        const auto& g01 = m_gradient[m_lattice[i + (by1 & kMask)]];
        const auto& g11 = m_gradient[m_lattice[j + (by1 & kMask)]];
        const auto sx = rx0 * rx0 * (3.f - 2.f * rx0);
        const auto sy = ry0 * ry0 * (3.f - 2.f * ry0);
        for(int k = 0; k < 4; ++k) {
            const auto u0 = rx0 * g00[0][k] + ry0 * g00[1][k];
            const auto v0 = rx1 * g10[0][k] + ry0 * g10[1][k];
            const auto u1 = rx0 * g01[0][k] + ry1 * g01[1][k];
            const auto v1 = rx1 * g11[0][k] + ry1 * g11[1][k];
            const auto a = u0 + sx * (v0 - u0);
            const auto b = u1 + sx * (v1 - u1);
            out[k] = a + sy * (b - a);
        }
    }

    static constexpr int kOffset = 4096;

private:
    static int toLattice(double value)
    {
        return value > -1e9 && value < 1e9 ? static_cast<int>(std::floor(value)) : 0;
    }

    static constexpr int kSize = 256;
    static constexpr int kMask = 255;
    static constexpr long long kModulus = 2147483647;
    int m_lattice[kSize + kSize + 2];
    float m_gradient[kSize + kSize + 2][2][4];
};

} // namespace

FilterImagePtr SVGFilterPrimitiveElement::applyTurbulence(const FilterContext& context) const
{
    auto [frequencyX, frequencyY] = pairOf(numbers(PropertyID::BaseFrequency), 0.f);
    if(!(frequencyX >= 0.f) || !(frequencyY >= 0.f))
        return createSolid(context, 0);
    const auto fractal = getAttribute(PropertyID::Type) == "fractalNoise";
    const auto stitches = getAttribute(PropertyID::StitchTiles) == "stitch";
    // From the ninth octave on they no longer change an 8-bit color.
    const auto octaves = static_cast<int>(std::clamp(number(PropertyID::NumOctaves, 1.f), 0.f, 9.f));
    double fx = frequencyX;
    double fy = frequencyY;

    const auto& tile = context.userSubregion;
    Turbulence::Stitch firstStitch{};
    if(stitches) {
        // The frequency is adjusted so that the tile holds a whole number of cells.
        auto adjust = [](double frequency, double size) {
            if(!(frequency > 0.0) || !(size > 0.0))
                return frequency;
            const auto low = std::floor(size * frequency) / size;
            const auto high = std::ceil(size * frequency) / size;
            return low > 0.0 && frequency / low < high / frequency ? low : high;
        };

        fx = adjust(fx, tile.w);
        fy = adjust(fy, tile.h);
        firstStitch.width = toInt(static_cast<float>(tile.w * fx + 0.5));
        firstStitch.height = toInt(static_cast<float>(tile.h * fy + 0.5));
        firstStitch.wrapX = toInt(static_cast<float>(Turbulence::kOffset + firstStitch.width));
        firstStitch.wrapY = toInt(static_cast<float>(Turbulence::kOffset + firstStitch.height));
    }

    const Turbulence turbulence(number(PropertyID::Seed, 0.f));
    const auto inverse = context.transform.inverse().matrix();
    const auto& tables = colorTables();
    auto image = createImage(context, context.subregion);
    for(int y = image->area.y0; y < image->area.y1; ++y) {
        auto out = image->row(y);
        for(int x = image->area.x0; x < image->area.x1; ++x) {
            // Chromium shifts the noise by half a unit; doing the same gives the same drawing.
            const double px = inverse.a * (x + 0.5) + inverse.c * (y + 0.5) + inverse.e + 0.5;
            const double py = inverse.b * (x + 0.5) + inverse.d * (y + 0.5) + inverse.f + 0.5;
            auto vx = px * fx;
            auto vy = py * fy;
            auto ratio = 1.f;
            auto stitch = firstStitch;
            float sum[4] = {0.f, 0.f, 0.f, 0.f};
            for(int octave = 0; octave < octaves; ++octave) {
                float value[4];
                turbulence.noise(vx, vy, stitches ? &stitch : nullptr, value);
                for(int k = 0; k < 4; ++k)
                    sum[k] += (fractal ? value[k] : std::abs(value[k])) * ratio;
                vx *= 2.0;
                vy *= 2.0;
                ratio *= 0.5f;
                if(stitches) {
                    stitch.width *= 2;
                    stitch.height *= 2;
                    stitch.wrapX = 2 * stitch.wrapX - Turbulence::kOffset;
                    stitch.wrapY = 2 * stitch.wrapY - Turbulence::kOffset;
                }
            }

            if(fractal) {
                for(auto& value : sum) {
                    value = (value + 1.f) * 0.5f;
                }
            }

            const auto a = clampUnit(sum[3]);
            *out++ = storePixel(Pixel{clampUnit(sum[0]) * a, clampUnit(sum[1]) * a, clampUnit(sum[2]) * a, a}, m_linear, tables);
        }
    }

    return image;
}

FilterImagePtr SVGFilterPrimitiveElement::applyConvolveMatrix(const FilterContext& context, const FilterImagePtr& input) const
{
    auto [orderX, orderY] = pairOf(numbers(PropertyID::Order), 3.f);
    const auto kernel = numbers(PropertyID::KernelMatrix);
    const auto valid = orderX >= 1.f && orderY >= 1.f && orderX == std::floor(orderX) && orderY == std::floor(orderY)
        && orderX * orderY <= kMaxKernelCells && kernel.size() == static_cast<size_t>(orderX * orderY);
    if(!valid)
        return createSolid(context, 0);
    const auto columns = static_cast<int>(orderX);
    const auto rows = static_cast<int>(orderY);
    const auto targetX = toInt(number(PropertyID::TargetX, static_cast<float>(columns / 2)));
    const auto targetY = toInt(number(PropertyID::TargetY, static_cast<float>(rows / 2)));
    if(targetX < 0 || targetX >= columns || targetY < 0 || targetY >= rows)
        return createSolid(context, 0);
    auto divisor = number(PropertyID::Divisor, 0.f);
    if(divisor == 0.f) {
        for(auto value : kernel)
            divisor += value;
        if(divisor == 0.f) {
            divisor = 1.f;
        }
    }

    const auto bias = number(PropertyID::Bias, 0.f);
    const auto preserveAlpha = getAttribute(PropertyID::PreserveAlpha) == "true";
    const auto& edge = getAttribute(PropertyID::EdgeMode);
    const auto none = edge == "none";
    const auto wraps = edge == "wrap";

    const auto bounds = context.subregion.intersected(context.canvas);
    if(bounds.isEmpty())
        return createSolid(context, 0);
    const auto& tables = colorTables();
    const auto stride = static_cast<size_t>(bounds.width());
    std::vector<Pixel> source(stride * bounds.height());
    std::vector<uint32_t> line(stride);
    for(int y = 0; y < bounds.height(); ++y) {
        input->load(bounds.y0 + y, bounds.x0, bounds.x1, line.data());
        for(size_t x = 0; x < stride; ++x) {
            auto p = loadPixel(line[x], m_linear, tables);
            if(preserveAlpha) {
                const auto c = unpremultiplied(p);
                p = Pixel{c.r, c.g, c.b, p.a};
            }

            source[y * stride + x] = p;
        }
    }

    auto locate = [&](int value, int size) {
        if(value >= 0 && value < size) return value;
        if(none) return -1;
        if(wraps) return ((value % size) + size) % size;
        return std::clamp(value, 0, size - 1);
    };

    auto image = createImage(context, bounds);
    for(int y = 0; y < bounds.height(); ++y) {
        auto out = image->row(bounds.y0 + y);
        for(int x = 0; x < bounds.width(); ++x) {
            Pixel sum{0.f, 0.f, 0.f, 0.f};
            for(int row = 0; row < rows; ++row) {
                const auto sy = locate(y - targetY + row, bounds.height());
                if(sy < 0)
                    continue;
                for(int column = 0; column < columns; ++column) {
                    const auto sx = locate(x - targetX + column, bounds.width());
                    if(sx < 0)
                        continue;
                    const auto weight = kernel[static_cast<size_t>(rows - 1 - row) * columns + (columns - 1 - column)];
                    const auto& p = source[sy * stride + sx];
                    sum = Pixel{sum.r + p.r * weight, sum.g + p.g * weight, sum.b + p.b * weight, sum.a + p.a * weight};
                }
            }

            const auto original = source[y * stride + x].a;
            const auto a = preserveAlpha ? original : clampUnit(sum.a / divisor + bias * original);
            auto finish = [&](float value) {
                const auto c = clampUnit(value / divisor + bias * (preserveAlpha ? 1.f : original));
                return preserveAlpha ? c * a : std::min(c, a);
            };

            out[x] = storePixel(Pixel{finish(sum.r), finish(sum.g), finish(sum.b), a}, m_linear, tables);
        }
    }

    return image;
}

FilterImagePtr SVGFilterPrimitiveElement::applyDisplacementMap(const FilterContext& context, const FilterImagePtr& input, const FilterImagePtr& map) const
{
    auto channelOf = [](const std::string& value) { return value == "R" ? 0 : value == "G" ? 1 : value == "B" ? 2 : 3; };
    const auto xChannel = channelOf(getAttribute(PropertyID::XChannelSelector));
    const auto yChannel = channelOf(getAttribute(PropertyID::YChannelSelector));
    const auto scale = number(PropertyID::Scale, 0.f);
    const auto& tables = colorTables();
    auto image = createImage(context, context.subregion);
    std::vector<uint32_t> line(image->area.width());
    for(int y = image->area.y0; y < image->area.y1; ++y) {
        map->load(y, image->area.x0, image->area.x1, line.data());
        auto out = image->row(y);
        for(int x = image->area.x0; x < image->area.x1; ++x) {
            const auto p = loadPixel(line[x - image->area.x0], m_linear, tables);
            const auto c = unpremultiplied(p);
            const float channels[4] = {c.r, c.g, c.b, p.a};
            const auto delta = deviceVector(context, scale * (channels[xChannel] - 0.5f), scale * (channels[yChannel] - 0.5f));
            const auto sx = toInt(std::floor(x + delta.x + 0.5f));
            const auto sy = toInt(std::floor(y + delta.y + 0.5f));
            *out++ = input->pixel(sx, sy);
        }
    }

    return image;
}

FilterImagePtr SVGFilterPrimitiveElement::applyLighting(const FilterContext& context, const FilterImagePtr& input) const
{
    const SVGElement* light = nullptr;
    for(const auto& child : children()) {
        auto element = toSVGElement(child);
        if(element && (element->id() == ElementID::FeDistantLight || element->id() == ElementID::FePointLight || element->id() == ElementID::FeSpotLight)) {
            light = element;
            break;
        }
    }

    if(light == nullptr)
        return createSolid(context, 0);
    auto lightNumber = [light](PropertyID id, float defaultValue) {
        std::string_view text(light->getAttribute(id));
        stripLeadingAndTrailingSpaces(text);
        float value;
        return !text.empty() && parseNumber(text, value) ? value : defaultValue;
    };

    struct Vector {
        float x;
        float y;
        float z;
    };

    auto normalize = [](Vector v) {
        const auto length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        return length > 0.f ? Vector{v.x / length, v.y / length, v.z / length} : Vector{0.f, 0.f, 0.f};
    };

    auto dot = [](const Vector& a, const Vector& b) { return a.x * b.x + a.y * b.y + a.z * b.z; };

    const auto specular = id() == ElementID::FeSpecularLighting;
    const auto depthScale = std::sqrt(context.xScale * context.yScale);
    const auto surfaceScale = number(PropertyID::SurfaceScale, 1.f) * depthScale;
    const auto constant = std::max(0.f, number(specular ? PropertyID::SpecularConstant : PropertyID::DiffuseConstant, 1.f));
    const auto exponent = std::clamp(number(PropertyID::SpecularExponent, 1.f), 1.f, 128.f);
    auto devicePoint = [&](PropertyID x, PropertyID y, PropertyID z) {
        const auto point = context.transform.mapPoint(context.origin.x + lightNumber(x, 0.f) * context.xUnit, context.origin.y + lightNumber(y, 0.f) * context.yUnit);
        const auto depthUnit = std::sqrt((context.xUnit * context.xUnit + context.yUnit * context.yUnit) / 2.f);
        return Vector{point.x, point.y, lightNumber(z, 0.f) * depthUnit * depthScale};
    };

    const auto distant = light->id() == ElementID::FeDistantLight;
    const auto spot = light->id() == ElementID::FeSpotLight;
    Vector direction{0.f, 0.f, 1.f};
    Vector position{0.f, 0.f, 0.f};
    Vector axis{0.f, 0.f, 0.f};
    auto spotExponent = 1.f;
    auto coneLimit = -1.f;
    if(distant) {
        const auto azimuth = lightNumber(PropertyID::Azimuth, 0.f) * 3.14159265f / 180.f;
        const auto elevation = lightNumber(PropertyID::Elevation, 0.f) * 3.14159265f / 180.f;
        direction = Vector{std::cos(azimuth) * std::cos(elevation), std::sin(azimuth) * std::cos(elevation), std::sin(elevation)};
    } else {
        position = devicePoint(PropertyID::X, PropertyID::Y, PropertyID::Z);
    }

    if(spot) {
        const auto target = devicePoint(PropertyID::PointsAtX, PropertyID::PointsAtY, PropertyID::PointsAtZ);
        axis = normalize(Vector{target.x - position.x, target.y - position.y, target.z - position.z});
        spotExponent = std::clamp(lightNumber(PropertyID::SpecularExponent, 1.f), 1.f, 128.f);
        const auto angle = std::abs(lightNumber(PropertyID::LimitingConeAngle, 0.f));
        if(angle > 0.f && angle <= 90.f) {
            coneLimit = std::cos(angle * 3.14159265f / 180.f);
        } else {
            coneLimit = 0.f;
        }
    }

    const auto& tables = colorTables();
    const auto color = loadPixel(m_lightingColor.opaqueColor().value(), m_linear, tables);
    const auto bounds = context.subregion.intersected(context.canvas);
    auto image = createImage(context, bounds);
    if(image->area.isEmpty())
        return image;
    const auto width = bounds.width();
    std::array<std::vector<uint32_t>, 3> lines;
    for(auto& line : lines)
        line.resize(width);
    if(bounds.height() > 0)
        input->load(bounds.y0, bounds.x0, bounds.x1, lines[2].data());
    for(int y = bounds.y0; y < bounds.y1; ++y) {
        std::swap(lines[0], lines[1]);
        std::swap(lines[1], lines[2]);
        if(y + 1 < bounds.y1)
            input->load(y + 1, bounds.x0, bounds.x1, lines[2].data());
        const auto first = y == bounds.y0 ? 1 : 0;
        const auto last = y + 1 == bounds.y1 ? 1 : 2;
        auto out = image->row(y);
        for(int x = 0; x < width; ++x) {
            auto alpha = [&](int row, int column) { return (lines[row][column] >> 24) / 255.f; };

            // Sobel over the pixels that exist, as the table of the specification for edges and corners does.
            const auto left = x > 0 ? x - 1 : x;
            const auto right = x + 1 < width ? x + 1 : x;
            auto gradientX = 0.f;
            auto weightX = 0.f;
            for(int row = first; row <= last; ++row) {
                const auto weight = row == 1 ? 2.f : 1.f;
                gradientX += weight * (alpha(row, right) - alpha(row, left));
                weightX += weight;
            }

            auto gradientY = 0.f;
            auto weightY = 0.f;
            for(int column = left; column <= right; ++column) {
                const auto weight = column == x ? 2.f : 1.f;
                gradientY += weight * (alpha(last, column) - alpha(first, column));
                weightY += weight;
            }

            const auto spanX = std::max(1, right - left);
            const auto spanY = std::max(1, last - first);
            const auto normal = normalize(Vector{
                -surfaceScale * 2.f * gradientX / (weightX * spanX),
                -surfaceScale * 2.f * gradientY / (weightY * spanY),
                1.f
            });

            auto toLight = direction;
            auto strength = 1.f;
            if(!distant) {
                toLight = normalize(Vector{
                    position.x - (bounds.x0 + x + 0.5f),
                    position.y - (y + 0.5f),
                    position.z - surfaceScale * alpha(1, x)
                });
            }

            if(spot) {
                // The edge of the cone is softened a little.
                constexpr float kSoftEdge = 0.016f;
                const auto cosine = -dot(toLight, axis);
                if(cosine <= coneLimit || cosine <= 0.f) {
                    strength = 0.f;
                } else {
                    strength = std::pow(cosine, spotExponent) * std::min(1.f, (cosine - coneLimit) / kSoftEdge);
                }
            }

            if(specular) {
                const auto half = normalize(Vector{toLight.x, toLight.y, toLight.z + 1.f});
                strength *= constant * std::pow(std::max(0.f, dot(normal, half)), exponent);
            } else {
                strength *= constant * std::max(0.f, dot(normal, toLight));
            }

            Pixel result{clampUnit(color.r * strength), clampUnit(color.g * strength), clampUnit(color.b * strength), 1.f};
            if(specular)
                result.a = std::max({result.r, result.g, result.b});
            out[x] = storePixel(result, m_linear, tables);
        }
    }

    return image;
}

FilterImagePtr SVGFilterPrimitiveElement::applyImage(const FilterContext& context) const
{
    const auto& href = getAttribute(PropertyID::Href);
    auto canvas = Canvas::create(toRect(context.canvas));
    if(!m_image.isNull()) {
        auto dstRect = context.userSubregion;
        Rect srcRect(0, 0, m_image.width(), m_image.height());
        if(dstRect.isEmpty() || srcRect.isEmpty())
            return createSolid(context, 0);
        SVGPreserveAspectRatio preserveAspectRatio(PropertyID::PreserveAspectRatio);
        const auto& attribute = getAttribute(PropertyID::PreserveAspectRatio);
        if(!attribute.empty())
            preserveAspectRatio.parse(attribute);
        preserveAspectRatio.transformRect(dstRect, srcRect);
        canvas->drawImage(m_image, dstRect, srcRect, context.transform);
    } else if(startsWith(href, "#") && !context.state->hasCycleReference(this)) {
        auto element = rootElement()->getElementById(std::string_view(href).substr(1));
        if(element == nullptr)
            return createSolid(context, 0);
        auto transform = context.transform;
        transform.translate(context.userSubregion.x, context.userSubregion.y);
        SVGRenderState newState(this, context.state, transform, SVGRenderMode::Painting, canvas);
        element->render(newState);
    } else {
        return createSolid(context, 0);
    }

    auto image = createImage(context, context.subregion);
    const auto pixels = reinterpret_cast<const uint32_t*>(plutovg_surface_get_data(canvas->surface()));
    for(int y = image->area.y0; y < image->area.y1; ++y) {
        const auto src = pixels + static_cast<size_t>(y - context.canvas.y0) * context.canvas.width() + (image->area.x0 - context.canvas.x0);
        std::copy_n(src, image->area.width(), image->row(y));
    }

    return image;
}

SVGFilterElement::SVGFilterElement(Document* document)
    : SVGElement(document, ElementID::Filter)
    , m_x(PropertyID::X, LengthDirection::Horizontal, LengthNegativeMode::Allow, -10.f, LengthUnits::Percent)
    , m_y(PropertyID::Y, LengthDirection::Vertical, LengthNegativeMode::Allow, -10.f, LengthUnits::Percent)
    , m_width(PropertyID::Width, LengthDirection::Horizontal, LengthNegativeMode::Allow, 120.f, LengthUnits::Percent)
    , m_height(PropertyID::Height, LengthDirection::Vertical, LengthNegativeMode::Allow, 120.f, LengthUnits::Percent)
    , m_filterUnits(PropertyID::FilterUnits, Units::ObjectBoundingBox)
    , m_primitiveUnits(PropertyID::PrimitiveUnits, Units::UserSpaceOnUse)
{
    addProperty(m_x);
    addProperty(m_y);
    addProperty(m_width);
    addProperty(m_height);
    addProperty(m_filterUnits);
    addProperty(m_primitiveUnits);
}

std::shared_ptr<SVGElement> SVGFilterElement::createFromFunctions(SVGElement* element, std::string_view input)
{
    auto filter = std::make_shared<SVGFilterElement>(element->document());
    filter->setParentElement(element);
    filter->setAttribute(0x1, PropertyID::Color_Interpolation_Filters, "sRGB");
    filter->m_outset = 0.f;

    LengthContext lengthContext(element);
    auto add = [&](SVGElement* parent, ElementID id, std::initializer_list<std::pair<PropertyID, std::string>> attributes) {
        auto child = static_cast<SVGElement*>(parent->addChild(SVGElement::create(element->document(), id)));
        for(const auto& attribute : attributes)
            child->setAttribute(0x1, attribute.first, attribute.second);
        return child;
    };

    auto transfer = [&](float slope, float intercept) {
        auto child = add(filter.get(), ElementID::FeComponentTransfer, {});
        for(auto id : {ElementID::FeFuncR, ElementID::FeFuncG, ElementID::FeFuncB}) {
            add(child, id, {{PropertyID::Type, "linear"}, {PropertyID::Slope, std::to_string(slope)}, {PropertyID::Intercept, std::to_string(intercept)}});
        }
    };

    while(skipOptionalSpaces(input)) {
        auto open = input.find('(');
        if(open == std::string_view::npos)
            return nullptr;
        const auto name = input.substr(0, open);
        input.remove_prefix(open + 1);
        size_t end = 0;
        for(int depth = 1; end < input.length(); ++end) {
            if(input[end] == '(') ++depth;
            else if(input[end] == ')' && --depth == 0) {
                break;
            }
        }

        if(end == input.length())
            return nullptr;
        auto arguments = input.substr(0, end);
        input.remove_prefix(end + 1);
        stripLeadingAndTrailingSpaces(arguments);

        if(name == "blur" || name == "drop-shadow") {
            std::vector<float> lengths;
            std::string color;
            while(skipOptionalSpaces(arguments)) {
                size_t count = 0;
                for(int depth = 0; count < arguments.length() && (depth > 0 || !IS_WS(arguments[count])); ++count)
                    depth += arguments[count] == '(' ? 1 : arguments[count] == ')' ? -1 : 0;
                auto word = arguments.substr(0, count);
                arguments.remove_prefix(count);
                if(Length length; length.parse(word, LengthNegativeMode::Allow)) {
                    if(length.units() == LengthUnits::Percent || (name == "blur" && length.units() == LengthUnits::None && length.value() != 0.f))
                        return nullptr;
                    lengths.push_back(lengthContext.valueForLength(length, LengthDirection::Diagonal));
                } else {
                    if(!color.empty())
                        return nullptr;
                    color.assign(word);
                }
            }

            // A function that is not valid makes the whole list invalid.
            if(name == "blur" ? lengths.size() > 1 || !color.empty() : lengths.size() < 2 || lengths.size() > 3)
                return nullptr;
            if(!lengths.empty() && lengths.size() != 2 && lengths.back() < 0.f)
                return nullptr;
            if(color.empty())
                color = "currentColor";
            lengths.resize(name == "blur" ? 1 : 3, 0.f);
            const auto deviation = std::to_string(std::max(0.f, lengths.back()));
            filter->m_outset += 3.f * std::max(0.f, lengths.back()) + 1.f;
            if(name == "blur") {
                add(filter.get(), ElementID::FeGaussianBlur, {{PropertyID::StdDeviation, deviation}});
            } else {
                filter->m_outset += std::max(std::abs(lengths[0]), std::abs(lengths[1]));
                add(filter.get(), ElementID::FeDropShadow, {{PropertyID::Dx, std::to_string(lengths[0])}, {PropertyID::Dy, std::to_string(lengths[1])},
                    {PropertyID::StdDeviation, deviation}, {PropertyID::Flood_Color, color}});
            }

            continue;
        }

        if(name == "hue-rotate") {
            SVGAngle angle(PropertyID::Unknown);
            if(!arguments.empty() && (!angle.parse(arguments) || (angle.value() != 0.f && !IS_ALPHA(arguments.back()))))
                return nullptr;
            add(filter.get(), ElementID::FeColorMatrix, {{PropertyID::Type, "hueRotate"}, {PropertyID::Values, std::to_string(angle.value())}});
            continue;
        }

        auto amount = 1.f;
        if(!arguments.empty()) {
            if(!parseNumber(arguments, amount))
                return nullptr;
            if(arguments == "%") {
                amount /= 100.f;
            } else if(!arguments.empty()) {
                return nullptr;
            }

            if(amount < 0.f) {
                return nullptr;
            }
        }

        const auto limited = std::min(1.f, amount);
        if(name == "saturate") {
            add(filter.get(), ElementID::FeColorMatrix, {{PropertyID::Type, "saturate"}, {PropertyID::Values, std::to_string(amount)}});
        } else if(name == "grayscale") {
            add(filter.get(), ElementID::FeColorMatrix, {{PropertyID::Type, "saturate"}, {PropertyID::Values, std::to_string(1.f - limited)}});
        } else if(name == "brightness") {
            transfer(amount, 0.f);
        } else if(name == "contrast") {
            transfer(amount, 0.5f - 0.5f * amount);
        } else if(name == "invert") {
            transfer(1.f - 2.f * limited, limited);
        } else if(name == "opacity") {
            auto child = add(filter.get(), ElementID::FeComponentTransfer, {});
            add(child, ElementID::FeFuncA, {{PropertyID::Type, "linear"}, {PropertyID::Slope, std::to_string(limited)}});
        } else if(name == "sepia") {
            const auto k = 1.f - limited;
            const float matrix[] = {
                0.393f + 0.607f * k, 0.769f - 0.769f * k, 0.189f - 0.189f * k, 0.f, 0.f,
                0.349f - 0.349f * k, 0.686f + 0.314f * k, 0.168f - 0.168f * k, 0.f, 0.f,
                0.272f - 0.272f * k, 0.534f - 0.534f * k, 0.131f + 0.869f * k, 0.f, 0.f,
                0.f, 0.f, 0.f, 1.f, 0.f
            };

            std::string values;
            for(auto value : matrix)
                values += std::to_string(value) + ' ';
            add(filter.get(), ElementID::FeColorMatrix, {{PropertyID::Type, "matrix"}, {PropertyID::Values, values}});
        } else {
            return nullptr;
        }
    }

    return filter;
}

Rect SVGFilterElement::filterRegion(const SVGElement* element, const Rect& previous) const
{
    if(m_outset >= 0.f) {
        auto region = previous;
        region.inflate(m_outset);
        return region;
    }

    LengthContext lengthContext(this, m_filterUnits.value());
    Rect region = {
        lengthContext.valueForLength(m_x),
        lengthContext.valueForLength(m_y),
        lengthContext.valueForLength(m_width),
        lengthContext.valueForLength(m_height)
    };

    if(m_filterUnits.value() == Units::ObjectBoundingBox) {
        auto bbox = element->fillBoundingBox();
        region.x = region.x * bbox.w + bbox.x;
        region.y = region.y * bbox.h + bbox.y;
        region.w = region.w * bbox.w;
        region.h = region.h * bbox.h;
    }

    if(!(region.w > 0.f) || !(region.h > 0.f))
        return Rect::Empty;
    return region;
}

constexpr int kSourceGraphic = -1;
constexpr int kSourceAlpha = -2;

// The alpha of the result of a step, for the ones of the filter after it, is a number below those.
constexpr int alphaOf(int index) { return kSourceAlpha - 1 - index; }
constexpr int stepOf(int input) { return input < kSourceAlpha ? alphaOf(input) : input; }

SVGFilterOperation::SVGFilterOperation(const std::vector<const SVGFilterElement*>& filters, const SVGRenderState& state, const Rect& visibleExtents)
    : m_element(state.element())
    , m_bbox(state.element()->fillBoundingBox())
    , m_visibleExtents(visibleExtents)
    , m_transform(state.currentTransform())
{
    auto filterRegion = m_element->strokeBoundingBox();
    for(auto filter : filters) {
        filterRegion = filter->filterRegion(m_element, filterRegion);
        std::map<std::string, int> results;
        const auto first = static_cast<int>(m_nodes.size());
        const auto source = first - 1; // the last step of the filter before, or the element
        for(const auto& child : filter->children()) {
            auto element = toSVGElement(child);
            if(element == nullptr || !element->isFilterPrimitiveElement())
                continue;
            Node node{static_cast<const SVGFilterPrimitiveElement*>(element), {}, filterRegion, filterRegion, filter->primitiveUnits(), Rect::Invalid};
            for(const auto& name : node.element->inputNames()) {
                auto input = static_cast<int>(m_nodes.size()) - 1;
                if(name == "SourceGraphic") {
                    input = source;
                } else if(name == "SourceAlpha") {
                    input = source < 0 ? kSourceAlpha : alphaOf(source);
                } else if(auto it = results.find(name); it != results.end()) {
                    input = it->second;
                }

                node.inputs.push_back(input);
            }

            // By default a step covers what its inputs cover.
            if(!node.inputs.empty() && element->id() != ElementID::FeTile
                && std::all_of(node.inputs.begin(), node.inputs.end(), [first](int input) { return input >= first; })) {
                node.region = Rect::Invalid;
                for(auto input : node.inputs) {
                    node.region.unite(m_nodes[input].region);
                }
            }

            node.region = node.element->subregion(node.region, m_bbox, node.units);
            const auto& result = element->getAttribute(PropertyID::Result);
            if(!result.empty())
                results[result] = static_cast<int>(m_nodes.size());
            m_nodes.push_back(std::move(node));
        }

        // A filter with nothing to do, or with nowhere to do it, leaves nothing.
        if(m_nodes.size() == static_cast<size_t>(first) || filterRegion.isEmpty()) {
            m_nodes.clear();
            return;
        }
    }

    // Most of the steps work along the axes of the element, so what is rotated is filtered first and rotated afterwards.
    const auto& matrix = state.currentTransform().matrix();
    const Size scale(m_transform.xScale(), m_transform.yScale());
    if((matrix.b != 0.f || matrix.c != 0.f) && scale.w > 0.f && scale.h > 0.f
        && !std::all_of(m_nodes.begin(), m_nodes.end(), [](const Node& node) { return node.element->worksInAnySpace(); })) {
        // The rotation starts at a whole pixel, so the one of a right angle changes none.
        const Point origin(std::floor(matrix.e), std::floor(matrix.f));
        const Transform rotation(matrix.a / scale.w, matrix.b / scale.w, matrix.c / scale.h, matrix.d / scale.h, 0.f, 0.f);
        const auto rest = rotation.inverse().mapPoint(matrix.e - origin.x, matrix.f - origin.y);
        m_transform = Transform::translated(rest.x, rest.y) * Transform::scaled(scale.w, scale.h);
        m_toDevice = Transform::translated(origin.x, origin.y) * rotation;
        m_visibleExtents = m_toDevice.inverse().mapRect(m_visibleExtents);
        m_isDeviceSpace = false;
    }

    // Every step is computed only where something visible depends on it, from the last one back to the source.
    auto source = Rect::Invalid;
    m_nodes.back().needed = m_visibleExtents.intersected(m_transform.mapRect(filterRegion));
    m_workExtents = m_nodes.back().needed;
    for(size_t i = m_nodes.size(); i-- > 0;) {
        auto& node = m_nodes[i];
        if(node.needed.isEmpty())
            continue;
        FilterContext context;
        prepareContext(context, node);
        const auto region = m_transform.mapRect(node.filterRegion);
        const auto reach = node.element->reach(context);
        if(node.element->dependsOnEdges()) {
            // These treat the edge of their area in a special way, so it is moved away from what is needed.
            node.needed.inflate(std::min(reach, kMaxReach));
            node.needed.intersect(region);
        }

        auto needed = region;
        if(reach >= 0.f) {
            needed = node.needed;
            needed.inflate(std::min(reach, kMaxReach) + 1.f);
            needed.intersect(region);
        }

        m_workExtents.unite(node.needed);
        for(auto input : node.inputs) {
            if(stepOf(input) >= 0) {
                m_nodes[stepOf(input)].needed.unite(needed);
            } else {
                source.unite(needed);
            }
        }
    }

    if(source.isValid())
        m_workExtents.unite(source);
    if(m_workExtents.isEmpty())
        return;
    const auto area = static_cast<double>(m_workExtents.w) * m_workExtents.h;
    if(area > kMaxFilterPixels)
        m_scale = static_cast<float>(std::sqrt(kMaxFilterPixels / area));
    m_scale = std::min(m_scale, 16384.f / std::max(m_workExtents.w, m_workExtents.h));
    if(m_scale < 1.f) {
        m_transform.postScale(m_scale, m_scale);
        m_toDevice.scale(1.f / m_scale, 1.f / m_scale);
        m_isDeviceSpace = false;
    }

    m_workExtents.scale(m_scale);
    if(source.isValid()) {
        source.scale(m_scale);
        m_sourceExtents = toRect(enclosingRect(source));
    }
}

SVGFilterOperation::~SVGFilterOperation() = default;

void SVGFilterOperation::prepareContext(FilterContext& context, const Node& node) const
{
    context.transform = m_transform;
    context.xScale = m_transform.xScale();
    context.yScale = m_transform.yScale();
    const auto useBox = node.units == Units::ObjectBoundingBox;
    context.origin = useBox ? Point(m_bbox.x, m_bbox.y) : Point();
    context.xUnit = useBox ? m_bbox.w : 1.f;
    context.yUnit = useBox ? m_bbox.h : 1.f;
}

std::shared_ptr<Canvas> SVGFilterOperation::apply(const SVGRenderState& state) const
{
    if(m_workExtents.isEmpty())
        return Canvas::create(0.f, 0.f, 1.f, 1.f);
    const auto& source = *state.canvas();
    FilterContext context;
    context.state = &state;
    context.canvas = enclosingRect(m_workExtents);
    const auto sourceRect = IntRect{source.x(), source.y(), source.x() + source.width(), source.y() + source.height()};
    const auto region = enclosingRect(m_transform.mapRect(m_nodes.front().filterRegion));

    auto paintBounds = m_transform.mapRect(m_element->strokeBoundingBox());
    paintBounds.inflate(1.f);
    auto graphic = std::make_shared<FilterImage>();
    graphic->subregion = region;
    if(!m_sourceExtents.isEmpty())
        graphic->area = enclosingRect(paintBounds).intersected(region).intersected(sourceRect);
    graphic->stride = source.width();
    graphic->pixels = reinterpret_cast<const uint32_t*>(plutovg_surface_get_data(source.surface()))
        + static_cast<size_t>(graphic->area.isEmpty() ? 0 : graphic->area.y0 - sourceRect.y0) * graphic->stride
        + (graphic->area.isEmpty() ? 0 : graphic->area.x0 - sourceRect.x0);
    auto alpha = std::make_shared<FilterImage>(*graphic);
    alpha->alphaOnly = true;

    // Every result is released as soon as nothing else needs it.
    std::vector<int> pending(m_nodes.size());
    for(const auto& node : m_nodes) {
        if(node.needed.isEmpty())
            continue;
        for(auto input : node.inputs) {
            if(stepOf(input) >= 0) {
                ++pending[stepOf(input)];
            }
        }
    }

    std::vector<FilterImagePtr> results(m_nodes.size());
    for(size_t i = 0; i < m_nodes.size(); ++i) {
        const auto& node = m_nodes[i];
        if(node.needed.isEmpty())
            continue;
        std::vector<FilterImagePtr> inputs;
        for(auto input : node.inputs) {
            if(const auto step = stepOf(input); step >= 0) {
                inputs.push_back(results[step]);
                if(input != step) {
                    auto image = std::make_shared<FilterImage>(*results[step]);
                    if(!image->storage.empty())
                        image->pixels = image->storage.data();
                    image->alphaOnly = true;
                    image->color &= 0xFF000000;
                    inputs.back() = std::move(image);
                }

                if(--pending[step] == 0) {
                    results[step].reset();
                }
            } else {
                inputs.push_back(input == kSourceAlpha ? alpha : graphic);
            }
        }

        prepareContext(context, node);
        const auto region = enclosingRect(m_transform.mapRect(node.filterRegion));
        context.userSubregion = node.region;
        context.wholeSubregion = enclosingRect(context.transform.mapRect(context.userSubregion));
        auto needed = node.needed;
        needed.scale(m_scale);
        context.subregion = context.wholeSubregion.intersected(region).intersected(enclosingRect(needed));
        results[i] = node.element->apply(context, inputs);
    }

    auto visible = m_visibleExtents;
    visible.scale(m_scale);
    const auto& lastRegion = m_nodes.back().filterRegion;
    const auto output = enclosingRect(visible).intersected(enclosingRect(m_transform.mapRect(lastRegion))).intersected(context.canvas);
    if(output.isEmpty())
        return Canvas::create(0.f, 0.f, 1.f, 1.f);
    auto canvas = Canvas::create(toRect(output));
    auto pixels = reinterpret_cast<uint32_t*>(plutovg_surface_get_data(canvas->surface()));
    for(int y = output.y0; y < output.y1; ++y)
        results.back()->load(y, output.x0, output.x1, pixels + static_cast<size_t>(y - output.y0) * output.width());

    // The subregions are aligned rectangles, so the slanted edges of a rotated region are cut here.
    const auto& matrix = m_transform.matrix();
    if((matrix.b != 0.f || matrix.c != 0.f) && (matrix.a != 0.f || matrix.d != 0.f)) {
        auto mask = Canvas::create(toRect(output));
        Path path;
        path.addRect(lastRegion);
        mask->setColor(Color::White);
        mask->fillPath(path, FillRule::NonZero, m_transform);
        canvas->blendCanvas(*mask, BlendMode::Dst_In, 1.f);
    }

    return canvas;
}

} // namespace lunasvg
