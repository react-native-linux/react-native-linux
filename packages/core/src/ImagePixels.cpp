#include "ImagePixels.h"

#include "include/codec/SkGifDecoder.h"
#include "include/codec/SkJpegDecoder.h"
#include "include/codec/SkPngDecoder.h"
#include "include/core/SkColorType.h"
#include "include/core/SkImageInfo.h"

#include <array>
#include <cstddef>
#include <new>
#include <utility>
#include <webp/decode.h>

namespace react_native_linux {

namespace {

constexpr int64_t kMaximumPixelCount = 128LL * 1024 * 1024;
constexpr int kBytesPerPixel = 4;

// Passing the decoders explicitly rather than relying on `SkCodecs::Register` keeps the supported set visible here
// instead of depending on which objects the linker happened to pull in. The pinned Skia archive has no WebP codec, so
// WebP goes through the system's libwebp. See *Image* in docs/cpp-toolchain.md.
constexpr std::array<SkCodecs::Decoder, 3> kImageDecoders{SkPngDecoder::Decoder(), SkJpegDecoder::Decoder(),
                                                          SkGifDecoder::Decoder()};

bool isDecodableSize(int width, int height) {
    return width > 0 && height > 0 && int64_t{width} * height <= kMaximumPixelCount;
}

ImagePixels allocatePixels(int width, int height) {
    return {.rgba = std::vector<uint8_t>(static_cast<size_t>(width) * static_cast<size_t>(height) * kBytesPerPixel),
            .width = width,
            .height = height};
}

std::optional<ImagePixels> decodeWebP(std::span<const uint8_t> encoded, SkAlphaType alphaType) {
    WebPDecoderConfig config;

    if (WebPInitDecoderConfig(&config) == 0 ||
        WebPGetFeatures(encoded.data(), encoded.size(), &config.input) != VP8_STATUS_OK ||
        config.input.has_animation != 0 || !isDecodableSize(config.input.width, config.input.height)) {
        return std::nullopt;
    }

    ImagePixels pixels = allocatePixels(config.input.width, config.input.height);

    config.output.colorspace = alphaType == kPremul_SkAlphaType ? MODE_rgbA : MODE_RGBA;
    config.output.is_external_memory = 1;
    config.output.u.RGBA = {
        .rgba = pixels.rgba.data(), .stride = pixels.width * kBytesPerPixel, .size = pixels.rgba.size()};

    if (WebPDecode(encoded.data(), encoded.size(), &config) != VP8_STATUS_OK) {
        return std::nullopt;
    }

    return pixels;
}

} // namespace

std::unique_ptr<SkCodec> makeImageCodec(sk_sp<SkData> encoded) {
    std::unique_ptr<SkCodec> codec = SkCodec::MakeFromData(std::move(encoded), kImageDecoders);

    if (codec == nullptr || !isDecodableSize(codec->dimensions().width(), codec->dimensions().height())) {
        return nullptr;
    }

    return codec;
}

std::optional<ImagePixels> decodeImagePixels(std::span<const uint8_t> encoded, SkAlphaType alphaType) {
    try {
        const std::unique_ptr<SkCodec> codec = makeImageCodec(SkData::MakeWithoutCopy(encoded.data(), encoded.size()));

        if (codec == nullptr) {
            return decodeWebP(encoded, alphaType);
        }

        const SkImageInfo info = SkImageInfo::Make(codec->dimensions(), kRGBA_8888_SkColorType, alphaType);
        ImagePixels pixels = allocatePixels(info.width(), info.height());

        if (codec->getPixels(info, pixels.rgba.data(), info.minRowBytes()) != SkCodec::kSuccess) {
            return std::nullopt;
        }

        return pixels;
    } catch (const std::bad_alloc&) {
        return std::nullopt;
    }
}

} // namespace react_native_linux
