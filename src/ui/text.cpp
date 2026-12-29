#include "ui/text.hpp"

#include "core/environment.hpp"
#include "core/file_stream.hpp"
#include "core/path.hpp"
#include "geist_regular_generated.hpp"
#include "geist_semibold_generated.hpp"

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace mote {

namespace {

constexpr int kMaxGlyphBitmap = 128;

}

constexpr int kMaxFallbackFonts = 4;
constexpr int kFallbackBasePixelSize = 22;

#if defined(_WIN32)
struct __unsafe MappedFontFile {
    const uint8_t* data = nullptr;
    size_t size = 0;
    HANDLE mapping = nullptr;

    __unsafe ~MappedFontFile() {
        close();
    }

    MappedFontFile() = default;
    MappedFontFile(const MappedFontFile&) = delete;
    MappedFontFile& operator=(const MappedFontFile&) = delete;
    MappedFontFile(MappedFontFile&&) = delete;
    MappedFontFile& operator=(MappedFontFile&&) = delete;

    __unsafe bool open(const std::string& path) {
        close();
        HANDLE file = CreateFileA(
            path.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr
        );
        if (file == INVALID_HANDLE_VALUE) {
            return false;
        }
        LARGE_INTEGER length{};
        if (!GetFileSizeEx(file, &length) || length.QuadPart <= 0 ||
            length.QuadPart > 64LL * 1024 * 1024) {
            CloseHandle(file);
            return false;
        }
        mapping = CreateFileMappingA(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        CloseHandle(file);
        if (mapping == nullptr) {
            return false;
        }
        void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
        if (view == nullptr) {
            CloseHandle(mapping);
            mapping = nullptr;
            return false;
        }
        data = static_cast<const uint8_t*>(view);
        size = static_cast<size_t>(length.QuadPart);
        return true;
    }

    __unsafe void close() {
        if (data != nullptr) {
            UnmapViewOfFile(data);
            data = nullptr;
        }
        if (mapping != nullptr) {
            CloseHandle(mapping);
            mapping = nullptr;
        }
        size = 0;
    }
};
#else
struct __unsafe MappedFontFile {
    const uint8_t* data = nullptr;
    size_t size = 0;

    __unsafe ~MappedFontFile() {
        close();
    }

    MappedFontFile() = default;
    MappedFontFile(const MappedFontFile&) = delete;
    MappedFontFile& operator=(const MappedFontFile&) = delete;
    MappedFontFile(MappedFontFile&&) = delete;
    MappedFontFile& operator=(MappedFontFile&&) = delete;

    __unsafe bool open(const std::string& path) {
        close();
        const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (descriptor < 0) {
            return false;
        }
        struct stat status{};
        if (::fstat(descriptor, &status) != 0 || status.st_size <= 0 ||
            status.st_size > 64LL * 1024 * 1024) {
            ::close(descriptor);
            return false;
        }
        void* view = ::mmap(
            nullptr,
            static_cast<size_t>(status.st_size),
            PROT_READ,
            MAP_PRIVATE,
            descriptor,
            0
        );
        ::close(descriptor);
        if (view == MAP_FAILED) {
            return false;
        }
        data = static_cast<const uint8_t*>(view);
        size = static_cast<size_t>(status.st_size);
        return true;
    }

    __unsafe void close() {
        if (data != nullptr) {
            ::munmap(const_cast<uint8_t*>(data), size);
            data = nullptr;
        }
        size = 0;
    }
};
#endif

struct __unsafe FallbackFace {
    MappedFontFile file;
    std::unique_ptr<stbtt_fontinfo> info;
    float baseScale = 0.0f;
    bool usable = false;
};

struct __unsafe FallbackFonts {
    FallbackFace faces[kMaxFallbackFonts];
    int count = 0;
    size_t candidateIndex = 0;
};

namespace {

int quantizedPixelSize(float pixelSize) {
    return std::max(1, static_cast<int>(std::lround(pixelSize)));
}

uint32_t glyphHash(uint32_t codepoint, int pixelSize, bool bold) {
    return (codepoint * 2654435761u) ^ (static_cast<uint32_t>(pixelSize) * 2246822519u) ^
        (bold ? 0x9E3779B9u : 0u);
}

struct DecodedCodepoint {
    uint32_t codepoint = 0;
    uint32_t length = 1;
};

DecodedCodepoint decodeUtf8(std::string_view text, size_t offset) {
    if (offset >= text.size()) {
        return DecodedCodepoint{0, 0};
    }
    const auto first = static_cast<uint8_t>(text[offset]);
    if (first < 0x80) {
        return DecodedCodepoint{first, 1};
    }

    uint32_t codepoint = 0;
    uint32_t length = 0;
    if ((first & 0xE0) == 0xC0) {
        codepoint = first & 0x1F;
        length = 2;
    } else if ((first & 0xF0) == 0xE0) {
        codepoint = first & 0x0F;
        length = 3;
    } else if ((first & 0xF8) == 0xF0) {
        codepoint = first & 0x07;
        length = 4;
    } else {
        return DecodedCodepoint{0xFFFD, 1};
    }

    if (offset + length > text.size()) {
        return DecodedCodepoint{0xFFFD, 1};
    }
    for (uint32_t i = 1; i < length; ++i) {
        const auto next = static_cast<uint8_t>(text[offset + i]);
        if ((next & 0xC0) != 0x80) {
            return DecodedCodepoint{0xFFFD, 1};
        }
        codepoint = (codepoint << 6) | (next & 0x3F);
    }
    return DecodedCodepoint{codepoint, length};
}

void appendHomeFontPaths(std::vector<std::string>& paths) {
    const auto home = environmentValue("HOME");
    if (!home.has_value() || home->empty()) {
        return;
    }
    paths.push_back(*home + "/.local/share/fonts/NotoSansCJK-Regular.ttc");
    paths.push_back(*home + "/.local/share/fonts/DroidSansFallbackFull.ttf");
    paths.push_back(*home + "/.local/share/fonts/DejaVuSans.ttf");
    paths.push_back(*home + "/.fonts/DejaVuSans.ttf");
}

std::vector<std::string> fallbackCandidatePaths() {
    std::vector<std::string> paths;
#if defined(_WIN32)
    paths.push_back(std::string("C:\\Windows\\Fonts\\DroidSansFallbackFull.ttf"));
    paths.push_back(std::string("C:\\Windows\\Fonts\\msgothic.ttc"));
    paths.push_back(std::string("C:\\Windows\\Fonts\\YuGothM.ttc"));
    paths.push_back(std::string("C:\\Windows\\Fonts\\malgun.ttf"));
    paths.push_back(std::string("C:\\Windows\\Fonts\\msyh.ttc"));
    paths.push_back(std::string("C:\\Windows\\Fonts\\simsun.ttc"));
    paths.push_back(std::string("C:\\Windows\\Fonts\\segoeui.ttf"));
    paths.push_back(std::string("C:\\Windows\\Fonts\\arial.ttf"));
#else
    paths.push_back(
        std::string("/usr/share/fonts/google-droid-sans-fonts/DroidSansFallbackFull.ttf")
    );
    paths.push_back(std::string("/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf"));
    paths.push_back(std::string("/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc"));
    paths.push_back(std::string("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"));
    paths.push_back(std::string("/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc"));
    paths.push_back(std::string("/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc"));
    paths.push_back(
        std::string("/usr/share/fonts/google-noto-sans-cjk-vf-fonts/NotoSansCJK-VF.ttc")
    );
    paths.push_back(std::string("/usr/share/fonts/truetype/wqy/wqy-microhei.ttc"));
    paths.push_back(std::string("/usr/share/fonts/wenquanyi/wqy-zenhei/wqy-zenhei.ttc"));
    paths.push_back(std::string("/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc"));
    paths.push_back(std::string("/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf"));
    paths.push_back(std::string("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"));
    paths.push_back(std::string("/usr/share/fonts/TTF/DejaVuSans.ttf"));
    paths.push_back(std::string("/usr/share/fonts/google-noto-vf/NotoSansArabic[wght].ttf"));
    paths.push_back(std::string("/usr/share/fonts/google-noto/NotoSans-Regular.ttf"));
    paths.push_back(std::string("/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"));
    paths.push_back(
        std::string("/usr/share/fonts/liberation-sans-fonts/LiberationSans-Regular.ttf")
    );
    paths.push_back(std::string("/System/Library/Fonts/PingFang.ttc"));
    paths.push_back(std::string("/System/Library/Fonts/Hiragino Sans GB.ttc"));
    paths.push_back(std::string("/System/Library/Fonts/STHeiti Light.ttc"));
    paths.push_back(std::string("/Library/Fonts/Arial Unicode.ttf"));
    paths.push_back(std::string("/System/Library/Fonts/Supplemental/Arial Unicode.ttf"));
    appendHomeFontPaths(paths);
#endif
    return paths;
}

__unsafe bool tryInitFallbackFace(FallbackFace& face) {
    const int fontSizeCount = stbtt_GetNumberOfFonts(face.file.data);
    const int attempts = std::clamp(fontSizeCount, 1, 4);
    for (int index = 0; index < attempts; ++index) {
        const int offset = stbtt_GetFontOffsetForIndex(face.file.data, index);
        if (offset < 0) {
            continue;
        }
        face.info = std::make_unique<stbtt_fontinfo>();
        if (stbtt_InitFont(face.info.get(), face.file.data, offset)) {
            face.baseScale = stbtt_ScaleForPixelHeight(
                face.info.get(),
                static_cast<float>(kFallbackBasePixelSize)
            );
            face.usable = true;
            return true;
        }
        face.info.reset();
    }
    return false;
}

// stb_truetype and SDL are external C libraries not annotated for Safe C++.
__unsafe std::intptr_t fallbackFontsCreate() {
    return reinterpret_cast<std::intptr_t>(new FallbackFonts());
}

__unsafe void fallbackFontsDestroy(std::intptr_t handle) {
    delete reinterpret_cast<FallbackFonts*>(handle);
}

__unsafe std::intptr_t
fallbackFindLoaded(std::intptr_t handle, uint32_t codepoint, float& faceScale) {
    auto* fonts = reinterpret_cast<FallbackFonts*>(handle);
    if (fonts == nullptr) {
        return 0;
    }
    for (int index = 0; index < fonts->count; ++index) {
        auto& face = fonts->faces[index];
        if (face.usable &&
            stbtt_FindGlyphIndex(face.info.get(), static_cast<int>(codepoint)) != 0) {
            faceScale = face.baseScale;
            return reinterpret_cast<std::intptr_t>(face.info.get());
        }
    }
    return 0;
}

__unsafe size_t fallbackCandidateIndex(std::intptr_t handle) {
    auto* fonts = reinterpret_cast<FallbackFonts*>(handle);
    return fonts != nullptr ? fonts->candidateIndex : 0;
}

__unsafe void fallbackAdvanceCandidate(std::intptr_t handle) {
    auto* fonts = reinterpret_cast<FallbackFonts*>(handle);
    if (fonts != nullptr) {
        ++fonts->candidateIndex;
    }
}

__unsafe bool fallbackHasRoom(std::intptr_t handle) {
    auto* fonts = reinterpret_cast<FallbackFonts*>(handle);
    return fonts != nullptr && fonts->count < kMaxFallbackFonts;
}

__unsafe std::intptr_t
fallbackLoadNext(std::intptr_t handle, const std::string& path, float& faceScale) {
    auto* fonts = reinterpret_cast<FallbackFonts*>(handle);
    if (fonts == nullptr || fonts->count >= kMaxFallbackFonts) {
        return 0;
    }
    auto& face = fonts->faces[fonts->count];
    if (!face.file.open(path)) {
        return 0;
    }
    if (!tryInitFallbackFace(face)) {
        face.file.close();
        return 0;
    }
    ++fonts->count;
    faceScale = face.baseScale;
    return reinterpret_cast<std::intptr_t>(face.info.get());
}

__unsafe int stbFontOffsetForIndex(std::span<const uint8_t> data, int index) {
    return stbtt_GetFontOffsetForIndex(data.data(), index);
}

__unsafe std::intptr_t stbCreateFont(std::span<const uint8_t> data, int offset) {
    auto* face = new stbtt_fontinfo();
    if (!stbtt_InitFont(face, data.data(), offset)) {
        delete face;
        return 0;
    }
    return reinterpret_cast<std::intptr_t>(face);
}

__unsafe void stbDestroyFont(std::intptr_t handle) {
    delete reinterpret_cast<stbtt_fontinfo*>(handle);
}

__unsafe float stbScaleForPixelHeight(std::intptr_t handle, float pixelHeight) {
    return stbtt_ScaleForPixelHeight(reinterpret_cast<stbtt_fontinfo*>(handle), pixelHeight);
}

__unsafe void stbFontVMetrics(std::intptr_t handle, int& ascent, int& descent, int& lineGap) {
    stbtt_GetFontVMetrics(reinterpret_cast<stbtt_fontinfo*>(handle), &ascent, &descent, &lineGap);
}

__unsafe bool stbFontHasGlyph(std::intptr_t handle, uint32_t codepoint) {
    return stbtt_FindGlyphIndex(
               reinterpret_cast<stbtt_fontinfo*>(handle),
               static_cast<int>(codepoint)
           ) != 0;
}

__unsafe void stbCodepointHMetrics(std::intptr_t handle, uint32_t codepoint, int& advance) {
    int bearing = 0;
    stbtt_GetCodepointHMetrics(
        reinterpret_cast<stbtt_fontinfo*>(handle),
        static_cast<int>(codepoint),
        &advance,
        &bearing
    );
}

__unsafe bool stbCodepointBitmapBox(
    std::intptr_t handle,
    uint32_t codepoint,
    float scale,
    int& x0,
    int& y0,
    int& x1,
    int& y1
) {
    stbtt_GetCodepointBitmapBox(
        reinterpret_cast<stbtt_fontinfo*>(handle),
        static_cast<int>(codepoint),
        scale,
        scale,
        &x0,
        &y0,
        &x1,
        &y1
    );
    return true;
}

__unsafe void stbMakeCodepointBitmap(
    std::intptr_t handle,
    std::span<uint8_t> bitmap,
    int width,
    int height,
    float scale,
    uint32_t codepoint
) {
    stbtt_MakeCodepointBitmap(
        reinterpret_cast<stbtt_fontinfo*>(handle),
        bitmap.data(),
        width,
        height,
        width,
        scale,
        scale,
        static_cast<int>(codepoint)
    );
}

__unsafe std::intptr_t sdlCreateTextAtlas(std::intptr_t renderer, int size, std::string& error) {
    auto* texture = SDL_CreateTexture(
        reinterpret_cast<SDL_Renderer*>(renderer),
        SDL_PIXELFORMAT_RGBA32,
        SDL_TEXTUREACCESS_STREAMING,
        size,
        size
    );
    if (texture == nullptr) {
        const auto* message = SDL_GetError();
        error = message != nullptr ? message : "unknown SDL error";
        return 0;
    }
    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST);
    return reinterpret_cast<std::intptr_t>(texture);
}

__unsafe void sdlDestroyTexture(std::intptr_t texture) {
    SDL_DestroyTexture(reinterpret_cast<SDL_Texture*>(texture));
}

__unsafe void sdlUpdateAtlasTexture(
    std::intptr_t texture,
    int x,
    int y,
    int width,
    int height,
    std::span<const uint8_t> pixels
) {
    SDL_Rect region{x, y, width, height};
    SDL_UpdateTexture(reinterpret_cast<SDL_Texture*>(texture), &region, pixels.data(), width * 4);
}

__unsafe void sdlSetTextureTint(std::intptr_t texture, Color color) {
    auto* handle = reinterpret_cast<SDL_Texture*>(texture);
    SDL_SetTextureColorMod(handle, color.r, color.g, color.b);
    SDL_SetTextureAlphaMod(handle, color.a);
}

__unsafe void sdlResetTextureTint(std::intptr_t texture) {
    auto* handle = reinterpret_cast<SDL_Texture*>(texture);
    SDL_SetTextureColorMod(handle, 255, 255, 255);
    SDL_SetTextureAlphaMod(handle, 255);
}

__unsafe void sdlRenderTexture(
    std::intptr_t renderer,
    std::intptr_t texture,
    float sourceX,
    float sourceY,
    float sourceWidth,
    float sourceHeight,
    float destX,
    float destY,
    float destWidth,
    float destHeight
) {
    const SDL_FRect source{sourceX, sourceY, sourceWidth, sourceHeight};
    const SDL_FRect destination{destX, destY, destWidth, destHeight};
    SDL_RenderTexture(
        reinterpret_cast<SDL_Renderer*>(renderer),
        reinterpret_cast<SDL_Texture*>(texture),
        &source,
        &destination
    );
}

__unsafe void
sdlDrawFallbackText(float x, float y, std::string_view text, Color color, std::intptr_t renderer) {
    auto* handle = reinterpret_cast<SDL_Renderer*>(renderer);
    SDL_SetRenderDrawColor(handle, color.r, color.g, color.b, color.a);
    const std::string copy(text);
    SDL_RenderDebugText(handle, x, y, copy.c_str());
}

}

TextRenderer::TextRenderer() = default;

TextRenderer::~TextRenderer() {
    destroy();
}

Outcome<void> TextRenderer::create(std::intptr_t renderer, const std::string& fontOverride) {
    destroy();
    sdlHandle = renderer;
    for (auto& glyph : glyphs) {
        glyph = Glyph{};
    }

    std::string atlasError;
    atlasTextureHandle = sdlCreateTextAtlas(sdlHandle, kAtlasSize, atlasError);
    if (atlasTextureHandle == 0) {
        return failure("failed to create text atlas: " + atlasError);
    }

    std::span<const uint8_t> regularData(fonts::kGeistRegular);
    std::span<const uint8_t> semiboldData(fonts::kGeistSemiBold);
    if (!fontOverride.empty()) {
        auto fileResult = FileStream::openRead(fontOverride);
        if (!fileResult.has_value()) {
            fallback = true;
            return {};
        }
        auto& file = *fileResult;
        if (file.size() == 0 || file.size() > 16 * 1024 * 1024) {
            fallback = true;
            return {};
        }
        auto dataResult = file.readSpan(0, static_cast<size_t>(file.size()));
        if (!dataResult.has_value()) {
            fallback = true;
            return {};
        }
        fontData = std::move(*dataResult);
        regularData = std::span<const uint8_t>(fontData);
        semiboldData = regularData;
    }

    const int regularOffset = stbFontOffsetForIndex(regularData, 0);
    const int semiboldOffset = stbFontOffsetForIndex(semiboldData, 0);
    if (regularOffset < 0 || semiboldOffset < 0) {
        destroy();
        return failure("failed to load font");
    }
    fontHandle = stbCreateFont(regularData, regularOffset);
    boldFontHandle = stbCreateFont(semiboldData, semiboldOffset);
    if (fontHandle == 0 || boldFontHandle == 0) {
        destroy();
        return failure("failed to load font");
    }

    baseScale = stbScaleForPixelHeight(fontHandle, static_cast<float>(kBasePixelSize));
    boldBaseScale = stbScaleForPixelHeight(boldFontHandle, static_cast<float>(kBasePixelSize));
    int ascent = 0;
    int descent = 0;
    int lineGap = 0;
    stbFontVMetrics(fontHandle, ascent, descent, lineGap);
    baseAscent = static_cast<float>(ascent) * baseScale;
    baseDescent = static_cast<float>(descent) * baseScale;
    baseLineGap = static_cast<float>(lineGap) * baseScale;
    return {};
}

void TextRenderer::destroy() {
    if (atlasTextureHandle != 0) {
        sdlDestroyTexture(atlasTextureHandle);
        atlasTextureHandle = 0;
    }
    if (fontHandle != 0) {
        stbDestroyFont(fontHandle);
        fontHandle = 0;
    }
    if (boldFontHandle != 0) {
        stbDestroyFont(boldFontHandle);
        boldFontHandle = 0;
    }
    fontData.clear();
    fontData.shrink_to_fit();
    if (fallbackFontsHandle != 0) {
        fallbackFontsDestroy(fallbackFontsHandle);
        fallbackFontsHandle = 0;
    }
    sdlHandle = 0;
    fallback = false;
    atlasFull = false;
}

void TextRenderer::resetAtlas() {
    for (auto& glyph : glyphs) {
        glyph = Glyph{};
    }
    shelfX = 1;
    shelfY = 1;
    shelfHeight = 0;
    atlasFull = false;
}

void TextRenderer::beginFrame() {
    if (atlasFull) {
        resetAtlas();
    }
}

float TextRenderer::lineHeight(float pixelSize) const {
    if (fontHandle == 0) {
        return pixelSize;
    }
    const float ratio =
        static_cast<float>(quantizedPixelSize(pixelSize)) / static_cast<float>(kBasePixelSize);
    return (baseAscent - baseDescent + baseLineGap) * ratio;
}

float TextRenderer::ascent(float pixelSize) const {
    if (fontHandle == 0) {
        return pixelSize * 0.8f;
    }
    const float ratio =
        static_cast<float>(quantizedPixelSize(pixelSize)) / static_cast<float>(kBasePixelSize);
    return baseAscent * ratio;
}

TextRenderer::SelectedFace TextRenderer::selectFace(uint32_t codepoint, bool bold) {
    const bool useBold = bold && boldFontHandle != 0;
    const std::intptr_t primary = useBold ? boldFontHandle : fontHandle;
    const float primaryScale = useBold ? boldBaseScale : baseScale;
    if (primary == 0) {
        return SelectedFace{};
    }
    if (stbFontHasGlyph(primary, codepoint)) {
        return SelectedFace{primary, primaryScale};
    }
    if (fallbackFontsHandle == 0) {
        fallbackFontsHandle = fallbackFontsCreate();
    }
    float fallbackScale = 0.0f;
    const auto loaded = fallbackFindLoaded(fallbackFontsHandle, codepoint, fallbackScale);
    if (loaded != 0) {
        return SelectedFace{loaded, fallbackScale};
    }
    const auto candidates = fallbackCandidatePaths();
    while (fallbackCandidateIndex(fallbackFontsHandle) < candidates.size() &&
           fallbackHasRoom(fallbackFontsHandle)) {
        const auto candidate = fallbackCandidateIndex(fallbackFontsHandle);
        fallbackAdvanceCandidate(fallbackFontsHandle);
        const auto& path = candidates[candidate];
        if (!std::filesystem::is_regular_file(pathFromUtf8(path))) {
            continue;
        }
        float faceScale = 0.0f;
        const auto face = fallbackLoadNext(fallbackFontsHandle, path, faceScale);
        if (face == 0) {
            continue;
        }
        if (stbFontHasGlyph(face, codepoint)) {
            return SelectedFace{face, faceScale};
        }
    }
    return SelectedFace{primary, primaryScale};
}

size_t TextRenderer::findGlyph(uint32_t codepoint, int pixelSize, bool bold) const {
    const auto start =
        static_cast<uint32_t>(glyphHash(codepoint, pixelSize, bold) % kGlyphTableSize);
    for (uint32_t probe = 0; probe < kGlyphTableSize; ++probe) {
        const auto& glyph = glyphs[(start + probe) % kGlyphTableSize];
        if (!glyph.used) {
            return kGlyphTableSize;
        }
        if (glyph.codepoint == codepoint && glyph.pixelSize == pixelSize && glyph.bold == bold) {
            return (start + probe) % kGlyphTableSize;
        }
    }
    return kGlyphTableSize;
}

size_t TextRenderer::rasterizeGlyph(uint32_t codepoint, int pixelSize, bool bold) {
    const auto existing = findGlyph(codepoint, pixelSize, bold);
    if (existing != kGlyphTableSize) {
        return existing;
    }
    if (fontHandle == 0 || sdlHandle == 0 || atlasTextureHandle == 0 || atlasFull) {
        return kGlyphTableSize;
    }
    const auto selection = selectFace(codepoint, bold);
    if (selection.info == 0) {
        return kGlyphTableSize;
    }

    const float ratio = static_cast<float>(pixelSize) / static_cast<float>(kBasePixelSize);
    const float scale = selection.baseScale * ratio;
    int advance = 0;
    stbCodepointHMetrics(selection.info, codepoint, advance);
    const float scaledAdvance = static_cast<float>(advance) * scale;

    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    stbCodepointBitmapBox(selection.info, codepoint, scale, x0, y0, x1, y1);
    const int width = x1 - x0;
    const int height = y1 - y0;
    if (width > kMaxGlyphBitmap || height > kMaxGlyphBitmap) {
        return kGlyphTableSize;
    }

    if (width > 0 && height > 0) {
        if (shelfX + width + 1 > kAtlasSize) {
            shelfX = 1;
            shelfY += shelfHeight + 1;
            shelfHeight = 0;
        }
        if (shelfY + height + 1 > kAtlasSize) {
            atlasFull = true;
            return kGlyphTableSize;
        }
    }

    const uint32_t slot = glyphHash(codepoint, pixelSize, bold) % kGlyphTableSize;
    uint32_t target = slot;
    for (uint32_t probe = 0; probe < kGlyphTableSize; ++probe) {
        const uint32_t index = (slot + probe) % kGlyphTableSize;
        if (!glyphs[index].used) {
            target = index;
            break;
        }
    }

    Glyph& glyph = glyphs[target];
    glyph = Glyph{};
    glyph.used = true;
    glyph.codepoint = codepoint;
    glyph.pixelSize = pixelSize;
    glyph.bold = bold;
    glyph.advance = scaledAdvance;
    glyph.xOffset = x0;
    glyph.yOffset = y0;

    if (width > 0 && height > 0) {
        std::array<uint8_t, kMaxGlyphBitmap * kMaxGlyphBitmap> bitmap{};
        const auto bitmapSpan = std::span<uint8_t>(bitmap).first(
            static_cast<size_t>(width) * static_cast<size_t>(height)
        );
        stbMakeCodepointBitmap(selection.info, bitmapSpan, width, height, scale, codepoint);
        glyph.atlasX = shelfX;
        glyph.atlasY = shelfY;
        glyph.width = width;
        glyph.height = height;

        std::array<uint8_t, kMaxGlyphBitmap * kMaxGlyphBitmap * 4> pixels{};
        for (int row = 0; row < height; ++row) {
            for (int column = 0; column < width; ++column) {
                const auto coverage = bitmap[static_cast<size_t>(row * width + column)];
                const size_t index = (static_cast<size_t>(row) * static_cast<size_t>(width) +
                                      static_cast<size_t>(column)) *
                    4;
                pixels[index] = 255;
                pixels[index + 1] = 255;
                pixels[index + 2] = 255;
                pixels[index + 3] = coverage;
            }
        }

        const auto pixelSpan = std::span<const uint8_t>(pixels).first(
            static_cast<size_t>(width) * static_cast<size_t>(height) * 4
        );
        sdlUpdateAtlasTexture(atlasTextureHandle, shelfX, shelfY, width, height, pixelSpan);
        shelfX += width + 1;
        shelfHeight = std::max(shelfHeight, height);
    }

    return target;
}

float TextRenderer::measureWidth(std::string_view text, float pixelSize, bool bold) {
    if (fallback || fontHandle == 0) {
        return static_cast<float>(text.size()) * 8.0f;
    }
    const float ratio =
        static_cast<float>(quantizedPixelSize(pixelSize)) / static_cast<float>(kBasePixelSize);
    float width = 0.0f;
    size_t offset = 0;
    while (offset < text.size()) {
        const auto decoded = decodeUtf8(text, offset);
        offset += decoded.length;
        const auto selection = selectFace(decoded.codepoint, bold);
        if (selection.info == 0) {
            continue;
        }
        int advance = 0;
        stbCodepointHMetrics(selection.info, decoded.codepoint, advance);
        width += static_cast<float>(advance) * selection.baseScale * ratio;
    }
    return width;
}

void TextRenderer::drawFallback(float x, float y, std::string_view text, Color color, float) {
    sdlDrawFallbackText(x, y, text, color, sdlHandle);
}

void TextRenderer::drawText(
    float x,
    float y,
    std::string_view text,
    Color color,
    float pixelSize,
    bool bold
) {
    if (text.empty()) {
        return;
    }
    if (fallback || fontHandle == 0 || atlasTextureHandle == 0) {
        drawFallback(x, y, text, color, pixelSize);
        return;
    }

    const int size = quantizedPixelSize(pixelSize);
    const float ratio = static_cast<float>(size) / static_cast<float>(kBasePixelSize);
    const float baseline = y + baseAscent * ratio;
    sdlSetTextureTint(atlasTextureHandle, color);

    float penX = x;
    size_t offset = 0;
    while (offset < text.size()) {
        const auto decoded = decodeUtf8(text, offset);
        offset += decoded.length;
        const auto glyphIndex = rasterizeGlyph(decoded.codepoint, size, bold);
        if (glyphIndex == kGlyphTableSize) {
            const auto selection = selectFace(decoded.codepoint, bold);
            if (selection.info == 0) {
                continue;
            }
            int advance = 0;
            stbCodepointHMetrics(selection.info, decoded.codepoint, advance);
            penX += static_cast<float>(advance) * selection.baseScale * ratio;
            continue;
        }

        const auto& glyph = glyphs[glyphIndex];
        if (glyph.width > 0 && glyph.height > 0) {
            const float destX =
                static_cast<float>(std::lround(penX)) + static_cast<float>(glyph.xOffset);
            const float destY =
                static_cast<float>(std::lround(baseline)) + static_cast<float>(glyph.yOffset);
            sdlRenderTexture(
                sdlHandle,
                atlasTextureHandle,
                static_cast<float>(glyph.atlasX),
                static_cast<float>(glyph.atlasY),
                static_cast<float>(glyph.width),
                static_cast<float>(glyph.height),
                destX,
                destY,
                static_cast<float>(glyph.width),
                static_cast<float>(glyph.height)
            );
        }
        penX += glyph.advance;
    }
    sdlResetTextureTint(atlasTextureHandle);
}

std::string
TextRenderer::truncateToWidth(std::string_view text, float maxWidth, float pixelSize, bool bold) {
    const std::string ellipsis = "...";
    const float ellipsisWidth = measureWidth(ellipsis, pixelSize, bold);
    if (maxWidth <= ellipsisWidth) {
        return {};
    }

    std::string result;
    float width = 0.0f;
    size_t offset = 0;
    while (offset < text.size()) {
        const auto decoded = decodeUtf8(text, offset);
        const auto selection = selectFace(decoded.codepoint, bold);
        int advance = 0;
        if (selection.info != 0) {
            stbCodepointHMetrics(selection.info, decoded.codepoint, advance);
        }
        const float ratio =
            static_cast<float>(quantizedPixelSize(pixelSize)) / static_cast<float>(kBasePixelSize);
        const float glyphWidth = static_cast<float>(advance) * selection.baseScale * ratio;
        if (width + glyphWidth + ellipsisWidth > maxWidth) {
            break;
        }
        result.append(text.substr(offset, decoded.length));
        width += glyphWidth;
        offset += decoded.length;
    }
    result += ellipsis;
    return result;
}

void TextRenderer::drawEllipsized(
    Rect area,
    std::string_view text,
    Color color,
    float pixelSize,
    bool bold
) {
    const float width = measureWidth(text, pixelSize, bold);
    if (width <= area.w) {
        drawText(area.x, area.y, text, color, pixelSize, bold);
        return;
    }
    const auto truncated = truncateToWidth(text, area.w, pixelSize, bold);
    if (!truncated.empty()) {
        drawText(area.x, area.y, truncated, color, pixelSize, bold);
    }
}

}
