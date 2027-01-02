#pragma once

#include <string>
#include <utility>

#include <react/renderer/attributedstring/AttributedString.h>

namespace react_native_linux {

/** One fragment of `text` in the default font at `fontSize`. */
inline facebook::react::AttributedString paragraphOf(const std::string& text, float fontSize) {
    facebook::react::AttributedString attributedString;
    facebook::react::AttributedString::Fragment fragment;

    fragment.string = text;
    fragment.textAttributes = facebook::react::TextAttributes::defaultTextAttributes();
    fragment.textAttributes.fontSize = fontSize;
    attributedString.appendFragment(std::move(fragment));

    return attributedString;
}

} // namespace react_native_linux
