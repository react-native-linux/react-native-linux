#pragma once

#include "include/codec/SkCodec.h"
#include "include/core/SkAlphaType.h"
#include "include/core/SkData.h"
#include "include/core/SkRefCnt.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace react_native_linux {

/**
 * One decoded picture: tightly packed RGBA8 rows in the file's stored orientation. An EXIF orientation is not applied,
 * so a caller that saves the pixels has to apply it itself. The colours are not converted, and a colour profile in the
 * file is not passed on.
 */
struct ImagePixels {
    std::vector<uint8_t> rgba;
    int width{};
    int height{};
};

/**
 * Skia's codec for PNG, JPEG or GIF bytes, or null when they are none of these or the picture is larger than
 * `decodeImagePixels` accepts. The bytes are untrusted; nothing is allocated for the pixels yet.
 */
std::unique_ptr<SkCodec> makeImageCodec(sk_sp<SkData> encoded);

/**
 * Decodes the first frame of a PNG, JPEG or GIF, or a still WebP, straight (`kUnpremul_SkAlphaType`) or premultiplied
 * (`kPremul_SkAlphaType`). Answers nothing for bytes that are broken, cut short, animated WebP, or declare more than
 * 128 Mi pixels, which is checked before the pixels are allocated, and when there is no memory for them. Safe to call
 * from any thread.
 */
std::optional<ImagePixels> decodeImagePixels(std::span<const uint8_t> encoded, SkAlphaType alphaType);

} // namespace react_native_linux
