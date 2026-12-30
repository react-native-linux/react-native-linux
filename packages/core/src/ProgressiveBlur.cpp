#include "ProgressiveBlur.h"

#include "include/core/SkImageFilter.h"
#include "include/core/SkM44.h"
#include "include/core/SkString.h"
#include "include/effects/SkImageFilters.h"
#include "include/effects/SkRuntimeEffect.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace react_native_linux {
namespace {

// Adapted from VARIABLE_GAUSSIAN_AGSL in @rnw-community/react-native-screen-chrome 3.5.3.
//
// MIT License
//
// Copyright (c) 2018-2025 Vitalii Yehorov and others
//
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
// documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
// rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
// permit persons to whom the Software is furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all copies or substantial portions of
// the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
// THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
// CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
// IN THE SOFTWARE.
constexpr char kVariableGaussian[] = R"(
    uniform shader content;
    uniform float edge;
    uniform float direction;
    uniform float bandHeight;
    uniform float plateauEnd;
    uniform float sigmaMax;
    uniform float logRatio;
    uniform float fadeSigma;
    uniform float2 axis;

    float sigmaAt(float y) {
        if (y >= bandHeight) {
            return 0.0;
        }
        float t = clamp((y - plateauEnd) / max(0.001, bandHeight - plateauEnd), 0.0, 1.0);
        float eased = (t < 0.25 ? t * t / 0.5 : t - 0.125) / 0.875;
        return sigmaMax * exp(-logRatio * eased);
    }

    half4 main(float2 p) {
        float s = sigmaAt((p.y - edge) * direction);
        half4 c = content.eval(p);
        if (s >= 0.3) {
            float k = -0.5 / (s * s);
            float stepSize = max(1.0, (3.0 * s) / 40.0);
            half4 sum = c;
            float weights = 1.0;
            for (int i = 1; i <= 40; i++) {
                float o = float(i) * stepSize;
                if (o > 3.0 * s + 0.001) {
                    break;
                }
                float w = exp(o * o * k);
                sum += w * (content.eval(p + axis * o) + content.eval(p - axis * o));
                weights += 2.0 * w;
            }
            c = sum / weights;
        }
        if (fadeSigma > 0.0) {
            c *= smoothstep(min(sigmaMax * exp(-logRatio), 0.5 * fadeSigma), fadeSigma, s);
        }
        return c;
    }
)";

constexpr float kSigmaFloor = 0.25F;
constexpr float kFadeSigma = 0.5F;

} // namespace

sk_sp<SkImageFilter> makeProgressiveBlur(float sigma, const BackdropRamp& ramp, const SkRect& band,
                                         sk_sp<SkImageFilter> input) {
    static const sk_sp<SkRuntimeEffect> effect = SkRuntimeEffect::MakeForShader(SkString(kVariableGaussian)).effect;
    SkRuntimeEffectBuilder pass(effect);
    pass.uniform("edge") = ramp.isBottom ? band.bottom() : band.top();
    pass.uniform("direction") = ramp.isBottom ? -1.0F : 1.0F;
    pass.uniform("bandHeight") = band.height();
    pass.uniform("plateauEnd") = ramp.plateau * band.height();
    pass.uniform("sigmaMax") = sigma;
    pass.uniform("logRatio") = std::log(std::max(sigma / kSigmaFloor, 1.0F));
    pass.uniform("fadeSigma") = 0.0F;
    pass.uniform("axis") = SkV2{1, 0};
    auto horizontal = SkImageFilters::RuntimeShader(pass, 3 * sigma, "content", std::move(input));
    pass.uniform("fadeSigma") = kFadeSigma;
    pass.uniform("axis") = SkV2{0, 1};
    return SkImageFilters::RuntimeShader(pass, 3 * sigma, "content", std::move(horizontal));
}

} // namespace react_native_linux
