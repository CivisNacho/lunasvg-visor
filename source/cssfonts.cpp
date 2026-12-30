#include "cssfonts.h"
#include "cssvalue.h"
#include "htmlelement.h"
#include "textshaping.h"
#include "svgparserutils.h"

#include <algorithm>
#include <cmath>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwrite_3.h>
#endif

namespace lunasvg {

static std::string unquote(std::string_view input)
{
    stripLeadingAndTrailingSpaces(input);
    if(input.length() >= 2 && (input.front() == '"' || input.front() == '\'') && input.back() == input.front())
        input = input.substr(1, input.length() - 2);
    stripLeadingAndTrailingSpaces(input);
    return std::string(input);
}

// The ones that are compressed for the web are opened by Windows.
static std::string unpackFont(std::string content)
{
    if(content.compare(0, 4, "wOFF") != 0 && content.compare(0, 4, "wOF2") != 0)
        return content;
    std::string output;
#ifdef _WIN32
    using CreateFactory = HRESULT(WINAPI*)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**);
    static const auto createFactory = [] {
        const auto module = LoadLibraryExW(L"dwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return module ? reinterpret_cast<CreateFactory>(reinterpret_cast<void*>(GetProcAddress(module, "DWriteCreateFactory"))) : nullptr;
    }();

    IDWriteFactory5* factory = nullptr;
    if(createFactory == nullptr || FAILED(createFactory(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory5), reinterpret_cast<IUnknown**>(&factory))))
        return output;
    IDWriteFontFileStream* stream = nullptr;
    const auto type = content[3] == '2' ? DWRITE_CONTAINER_TYPE_WOFF2 : DWRITE_CONTAINER_TYPE_WOFF;
    if(SUCCEEDED(factory->UnpackFontFile(type, content.data(), static_cast<UINT32>(content.length()), &stream))) {
        constexpr UINT64 kMaxSize = 1 << 26;
        UINT64 size = 0;
        const void* data = nullptr;
        void* context = nullptr;
        if(SUCCEEDED(stream->GetFileSize(&size)) && size > 0 && size <= kMaxSize && SUCCEEDED(stream->ReadFileFragment(&data, 0, size, &context))) {
            output.assign(static_cast<const char*>(data), static_cast<size_t>(size));
            stream->ReleaseFileFragment(context);
        }

        stream->Release();
    }

    factory->Release();
#endif
    return output;
}

DocumentFonts::~DocumentFonts()
{
    for(const auto& face : m_faces) {
        if(face.isOwn && !face.face.isNull()) {
            forgetFace(face.face);
        }
    }
}

void DocumentFonts::add(const std::map<std::string, std::string>& descriptors)
{
    constexpr size_t kMaxFaces = 512;
    auto valueOf = [&](const char* name) {
        const auto it = descriptors.find(name);
        return it == descriptors.end() ? std::string_view() : std::string_view(it->second);
    };

    Face face;
    face.family = unquote(valueOf("font-family"));
    face.source.assign(valueOf("src"));
    if(face.family.empty() || face.source.empty() || m_faces.size() >= kMaxFaces)
        return;
    std::vector<float> weights;
    for(auto word : splitCss(valueOf("font-weight"))) {
        auto weight = word == "bold" ? 700.f : 400.f;
        parseNumber(word, weight);
        weights.push_back(weight);
    }

    if(!weights.empty()) {
        face.minWeight = std::min(weights.front(), weights.back());
        face.maxWeight = std::max(weights.front(), weights.back());
    }

    const auto style = valueOf("font-style");
    face.isItalic = style.substr(0, 6) == "italic" || style.substr(0, 7) == "oblique";
    // U+0-7F, U+4??, U+2122
    for(auto word : splitCss(valueOf("unicode-range"), ',')) {
        if(word.length() < 3 || (word[0] | 0x20) != 'u' || word[1] != '+')
            continue;
        word.remove_prefix(2);
        uint32_t limits[2] = {};
        const auto dash = word.find('-');
        for(int i = 0; i < 2; ++i) {
            for(auto c : i == 0 ? word.substr(0, dash) : dash == std::string_view::npos ? word : word.substr(dash + 1)) {
                const auto digit = c == '?' ? (i == 0 ? 0 : 15) : isIntegralDigit(c, 16) ? toIntegralDigit(c) : 0;
                limits[i] = limits[i] * 16 + static_cast<uint32_t>(digit);
            }
        }

        face.ranges.emplace_back(limits[0], limits[1]);
    }

    m_faces.push_back(std::move(face));
}

void DocumentFonts::load(Face& face) const
{
    const auto source = std::exchange(face.source, std::string());
    for(auto item : splitCss(source, ',')) {
        const auto open = item.find('(');
        const auto close = open == std::string_view::npos ? open : closingParenthesis(item, open);
        if(close == std::string_view::npos)
            continue;
        const auto value = unquote(item.substr(open + 1, close - open - 1));
        if(equalsIgnoringCase(item.substr(0, open), "local")) {
            face.face = fontFaceCache()->getFontFace(value, face.minWeight, face.isItalic);
        } else {
            auto content = std::make_unique<std::string>(unpackFont(decodeDataResource(value)));
            if(content->empty())
                continue;
            const auto data = content.release();
            // It is destroyed also if it is not a font.
            face.face = FontFace(data->data(), data->length(), [](void* closure) { delete static_cast<std::string*>(closure); }, data);
            face.isOwn = !face.face.isNull();
            if(face.isOwn) {
                describeFace(face.face, face.maxWeight >= 600.f, face.isItalic);
            }
        }

        if(!face.face.isNull()) {
            return;
        }
    }
}

FontFace DocumentFonts::findFace(std::string_view family, float weight, bool isItalic, char32_t character) const
{
    // How far a weight is, with the rules of CSS.
    auto distanceOf = [&](const Face& face) {
        auto distance = face.isItalic == isItalic ? 0.f : 1e5f;
        if(weight >= face.minWeight && weight <= face.maxWeight)
            return distance;
        const auto isLighter = face.maxWeight < weight;
        const auto difference = isLighter ? weight - face.maxWeight : face.minWeight - weight;
        const auto prefersLighter = weight <= 500.f && !(weight >= 400.f && !isLighter && face.minWeight <= 500.f);
        return distance + difference + (weight > 500.f ? (isLighter ? 1e4f : 0.f) : isLighter == prefersLighter || !isLighter && !prefersLighter ? 0.f : 1e4f);
    };

    std::vector<std::pair<float, Face*>> found;
    for(auto& face : m_faces) {
        if(face.family.length() == family.length() && std::equal(family.begin(), family.end(), face.family.begin(), [](char a, char b) { return a == b || ((a | 0x20) == (b | 0x20) && IS_ALPHA(a) && IS_ALPHA(b)); })) {
            found.emplace_back(distanceOf(face), &face);
        }
    }

    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const auto wanted = character ? static_cast<uint32_t>(character) : 0x20u;
    for(const auto& [distance, face] : found) {
        const auto& ranges = face->ranges;
        if(!ranges.empty() && std::none_of(ranges.begin(), ranges.end(), [&](const auto& range) { return wanted >= range.first && wanted <= range.second; }))
            continue;
        if(face->face.isNull() && !face->source.empty())
            load(*face);
        if(!face->face.isNull() && (character == 0 || plutovg_font_face_has_glyph(face->face.get(), character))) {
            return face->face;
        }
    }

    return FontFace();
}

FontFace FontSource::findFace(char32_t character) const
{
    for(auto item : splitCss(families, ',')) {
        const auto family = unquote(item);
        if(family.empty())
            continue;
        FontFace face;
        if(fonts && !fonts->isEmpty())
            face = fonts->findFace(family, weight, isItalic, character);
        if(face.isNull())
            face = fontFaceCache()->getFontFace(family, weight, isItalic);
        if(!face.isNull() && (character == 0 || plutovg_font_face_has_glyph(face.get(), character))) {
            return face;
        }
    }

    return character ? FontFace() : fontFaceCache()->getFontFace(std::string(), weight, isItalic);
}

} // namespace lunasvg
