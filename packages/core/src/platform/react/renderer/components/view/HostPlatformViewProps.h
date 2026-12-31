#pragma once

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include <react/cxxstableapi/UmbrellaGuard.h>
#include <react/featureflags/ReactNativeFeatureFlags.h>
#include <react/renderer/components/view/BaseViewProps.h>
#include <react/renderer/core/propsConversions.h>

/**
 * Linux's `HostPlatformViewProps`, in place of the `platform/cxx` alias of `BaseViewProps` (ADR-0007). Every
 * target must compile against this file: the `view_props_header` CTest fails on an object that read the other one.
 */
namespace facebook::react {

/** react-native-windows' `HandledKeyboardEvent`. A modifier that is absent must not be held. */
struct HandledKeyEvent {
    std::string code{};
    bool altKey{};
    bool ctrlKey{};
    bool metaKey{};
    bool shiftKey{};
};

inline void fromRawValue(const PropsParserContext& context, const RawValue& value, HandledKeyEvent& result) {
    if (!value.hasType<std::unordered_map<std::string, RawValue>>()) {
        return;
    }
    const auto entries = static_cast<std::unordered_map<std::string, RawValue>>(value);
    const auto read = [&](const char* name, auto& field) {
        const auto entry = entries.find(name);
        if (entry != entries.end() && entry->second.hasValue()) {
            fromRawValue(context, entry->second, field);
        }
    };
    read("code", result.code);
    read("altKey", result.altKey);
    read("ctrlKey", result.ctrlKey);
    read("metaKey", result.metaKey);
    read("shiftKey", result.shiftKey);
}

struct HostPlatformViewProps : BaseViewProps {
    HostPlatformViewProps() = default;

    HostPlatformViewProps(const PropsParserContext& context, const HostPlatformViewProps& source, const RawProps& raw,
                          const std::function<bool(const std::string&)>& filterObjectKeys = nullptr)
        : BaseViewProps(context, source, raw, filterObjectKeys),
          keyDownEvents(ReactNativeFeatureFlags::enableCppPropsIteratorSetter()
                            ? source.keyDownEvents
                            : convertRawProp(context, raw, "keyDownEvents", source.keyDownEvents, {})) {}

    void setProp(const PropsParserContext& context, RawPropsPropNameHash hash, const char* propName,
                 const RawValue& value) {
        BaseViewProps::setProp(context, hash, propName, value);
        static auto defaults = HostPlatformViewProps{};
        switch (hash) { RAW_SET_PROP_SWITCH_CASE_BASIC(keyDownEvents); }
    }

    std::vector<HandledKeyEvent> keyDownEvents{};
};

} // namespace facebook::react
