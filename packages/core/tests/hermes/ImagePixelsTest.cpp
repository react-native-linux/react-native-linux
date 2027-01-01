#include "ImagePixels.h"

#include "include/core/SkAlphaType.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace react_native_linux {
namespace {

using Bytes = std::vector<uint8_t>;

Bytes asset(const std::string& name) {
    std::ifstream file(std::string(RNL_TEST_ASSET_DIR) + "/" + name, std::ios::binary);

    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

/** A lossless WebP header that declares `width` x `height` and carries no pixels. */
Bytes losslessHeader(uint32_t width, uint32_t height) {
    const uint32_t dimensions = (width - 1) | ((height - 1) << 14U);
    Bytes bytes{'R', 'I', 'F', 'F', 18, 0, 0, 0, 'W', 'E', 'B', 'P', 'V', 'P', '8', 'L', 6, 0, 0, 0, 0x2F};

    for (const uint32_t shift : {0U, 8U, 16U, 24U, 32U}) {
        bytes.push_back(shift == 32U ? 0 : static_cast<uint8_t>(dimensions >> shift));
    }

    return bytes;
}

TEST(ImagePixelsTest, StraightPixelsKeepTheColourUnderTransparency) {
    const std::optional<ImagePixels> pixels = decodeImagePixels(asset("rnl-test-alpha.webp"), kUnpremul_SkAlphaType);

    ASSERT_TRUE(pixels.has_value());
    EXPECT_EQ(pixels->width, 4);
    EXPECT_EQ(pixels->height, 2);
    EXPECT_EQ(pixels->rgba, (Bytes{255, 0,  0,  255, 0,   255, 0,  128, 0,   0,   255, 64, 250, 120, 40, 0,
                                   10,  20, 30, 255, 200, 100, 50, 128, 255, 255, 255, 1,  0,   0,   0,  0}));
}

TEST(ImagePixelsTest, PremultipliedPixelsAreScaledByTheirAlpha) {
    const std::optional<ImagePixels> pixels = decodeImagePixels(asset("rnl-test-alpha.webp"), kPremul_SkAlphaType);

    ASSERT_TRUE(pixels.has_value());
    EXPECT_EQ(pixels->rgba, (Bytes{255, 0,  0,  255, 0,   128, 0,  128, 0, 0, 64, 64, 0, 0, 0, 0,
                                   10,  20, 30, 255, 100, 50,  25, 128, 1, 1, 1,  1,  0, 0, 0, 0}));
}

TEST(ImagePixelsTest, LosslessWebPMatchesThePngItWasMadeFrom) {
    const std::optional<ImagePixels> png = decodeImagePixels(asset("rnl-test-image.png"), kUnpremul_SkAlphaType);
    const std::optional<ImagePixels> webp = decodeImagePixels(asset("rnl-test-lossless.webp"), kUnpremul_SkAlphaType);

    ASSERT_TRUE(png.has_value());
    ASSERT_TRUE(webp.has_value());
    EXPECT_EQ(webp->width, png->width);
    EXPECT_EQ(webp->height, png->height);
    EXPECT_EQ(webp->rgba, png->rgba);
}

TEST(ImagePixelsTest, TheFirstFrameOfAnAnimationDecodes) {
    const std::optional<ImagePixels> pixels = decodeImagePixels(asset("rnl-test-animation.gif"), kUnpremul_SkAlphaType);

    ASSERT_TRUE(pixels.has_value());
    EXPECT_EQ(pixels->width, 8);
    EXPECT_EQ(pixels->height, 6);
}

TEST(ImagePixelsTest, AFileCutShortAnywhereDecodesToNothing) {
    for (const char* name : {"rnl-test-alpha.webp", "rnl-test-lossy.webp", "rnl-test-lossless.webp"}) {
        const Bytes bytes = asset(name);

        ASSERT_TRUE(decodeImagePixels(bytes, kUnpremul_SkAlphaType).has_value());

        for (size_t length = 0; length < bytes.size(); ++length) {
            const Bytes head(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(length));

            EXPECT_FALSE(decodeImagePixels(head, kUnpremul_SkAlphaType).has_value()) << name << " at " << length;
        }
    }
}

TEST(ImagePixelsTest, AnyDamagedByteEitherFailsOrFillsTheDeclaredSize) {
    constexpr std::array<uint8_t, 3> kDamage{0x01, 0x80, 0xFF};

    for (const char* name :
         {"rnl-test-alpha.webp", "rnl-test-lossy.webp", "rnl-test-lossless.webp", "rnl-test-image.png"}) {
        const Bytes bytes = asset(name);

        for (size_t index = 0; index < bytes.size(); ++index) {
            for (const uint8_t damage : kDamage) {
                Bytes damaged = bytes;

                damaged[index] ^= damage;

                const std::optional<ImagePixels> pixels = decodeImagePixels(damaged, kPremul_SkAlphaType);

                if (pixels.has_value()) {
                    EXPECT_EQ(pixels->rgba.size(), size_t{4} * pixels->width * pixels->height);
                }
            }
        }
    }
}

TEST(ImagePixelsTest, ADeclaredSizeBeyondTheLimitIsRefused) {
    EXPECT_FALSE(decodeImagePixels(losslessHeader(16384, 16384), kUnpremul_SkAlphaType).has_value());
    EXPECT_FALSE(decodeImagePixels(losslessHeader(1, 1), kUnpremul_SkAlphaType).has_value());
}

} // namespace
} // namespace react_native_linux
