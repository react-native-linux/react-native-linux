#include "I18n.h"

#include "AsyncStorage.h"
#include "FrameWake.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <locale>
#include <ranges>
#include <unicode/uloc.h>
#include <utility>
#include <vector>

namespace react_native_linux {

namespace {

constexpr std::string_view kTrue = "true";
constexpr std::string_view kFalse = "false";
constexpr std::string_view kAllowRightToLeftKey = "allowRTL";
constexpr std::string_view kForceRightToLeftKey = "forceRTL";
constexpr std::string_view kSwapLeftAndRightKey = "swapLeftAndRightInRTL";

bool isPortableLocale(std::string_view locale) { return locale == "C" || locale == "POSIX"; }

std::string localeIdentifier(std::string_view locale) {
    std::string name(locale.substr(0, locale.find_first_of(".@")));
    if (name.empty() || isPortableLocale(name)) {
        return name;
    }
    constexpr std::array<std::pair<std::string_view, std::string_view>, 3> kScripts{
        {{"@latin", "_Latn"}, {"@cyrillic", "_Cyrl"}, {"@devanagari", "_Deva"}}};
    for (const auto& [modifier, script] : kScripts) {
        if (locale.ends_with(modifier)) {
            name.insert(std::min(name.find('_'), name.size()), script);
            break;
        }
    }
    return name;
}

/** BCP 47's shape, which is all `getNativeLocales` promises: subtags of one to eight ASCII letters and digits. */
bool isLanguageTag(std::string_view tag) {
    constexpr std::size_t kLongestSubtag = 8;

    return !tag.empty() && std::ranges::all_of(std::views::split(tag, '-'), [](const auto range) {
        const std::string_view subtag(range.begin(), range.end());

        return !subtag.empty() && subtag.size() <= kLongestSubtag && std::ranges::all_of(subtag, [](char character) {
            return std::isalnum(character, std::locale::classic());
        });
    });
}

void appendLanguageTag(std::vector<std::string>& tags, std::string locale) {
    std::ranges::replace(locale, '_', '-');

    if (isLanguageTag(locale) && std::ranges::find(tags, locale) == tags.end()) {
        tags.push_back(std::move(locale));
    }
}

} // namespace

std::string localeFromEnvironment(const char* category) {
    for (const char* variable : {"LC_ALL", category, "LANG"}) {
        const char* value = std::getenv(variable);

        if (value != nullptr && *value != '\0') {
            return localeIdentifier(value);
        }
    }

    return {};
}

std::vector<std::string> preferredLanguageTags() {
    const std::string locale = localeFromEnvironment();

    if (locale.empty() || isPortableLocale(locale)) {
        return {};
    }

    const char* languageList = std::getenv("LANGUAGE");
    std::vector<std::string> tags;

    for (const auto entry : std::views::split(std::string_view(languageList == nullptr ? "" : languageList), ':')) {
        std::string language = localeIdentifier(std::string_view(entry.begin(), entry.end()));

        // glibc's DCIGETTEXT ends its walk at a `C` or `POSIX` entry and leaves the message untranslated
        // (intl/dcigettext.c), so the locale is not tried after it.
        if (isPortableLocale(language)) {
            return tags;
        }

        appendLanguageTag(tags, std::move(language));
    }

    appendLanguageTag(tags, locale);

    return tags;
}

bool isRightToLeftLanguage(const std::string& localeIdentifier) noexcept {
    return uloc_isRightToLeft(localeIdentifier.c_str());
}

I18nModel::I18nModel(std::string localeIdentifier, std::shared_ptr<KeyValueStore> store)
    : localeIdentifier_(std::move(localeIdentifier)), store_(std::move(store)) {}

void I18nModel::restore() {
    const std::array<bool Choices::*, 3> storedChoices{&Choices::allowRightToLeft, &Choices::forceRightToLeft,
                                                       &Choices::swapLeftAndRightInRightToLeft};
    const std::vector<KeyValueStore::Entry> entries =
        store_->get(std::string(kDatabaseName), {std::string(kAllowRightToLeftKey), std::string(kForceRightToLeftKey),
                                                 std::string(kSwapLeftAndRightKey)});
    const std::scoped_lock lock(mutex_);

    for (std::size_t index = 0; index < storedChoices.size(); ++index) {
        if (entries.at(index).second.has_value()) {
            choices_.*storedChoices.at(index) = entries.at(index).second.value() == kTrue;
        }
    }

    hasPendingChange_ = true;
}

const std::string& I18nModel::localeIdentifier() const noexcept { return localeIdentifier_; }

bool I18nModel::isRightToLeft() const {
    const std::scoped_lock lock(mutex_);

    return isRightToLeftLocked();
}

bool I18nModel::doesSwapLeftAndRightInRightToLeft() const {
    const std::scoped_lock lock(mutex_);

    return choices_.swapLeftAndRightInRightToLeft;
}

void I18nModel::allowRightToLeft(bool isAllowed) {
    choose(&Choices::allowRightToLeft, kAllowRightToLeftKey, isAllowed);
}

void I18nModel::forceRightToLeft(bool isForced) { choose(&Choices::forceRightToLeft, kForceRightToLeftKey, isForced); }

void I18nModel::swapLeftAndRightInRightToLeft(bool isSwapped) {
    choose(&Choices::swapLeftAndRightInRightToLeft, kSwapLeftAndRightKey, isSwapped);
}

std::optional<LayoutDirectionRequest> I18nModel::takeLayoutDirectionChange() {
    const std::scoped_lock lock(mutex_);

    if (!std::exchange(hasPendingChange_, false)) {
        return std::nullopt;
    }

    const bool isRightToLeft = isRightToLeftLocked();

    return LayoutDirectionRequest{.layoutDirection = isRightToLeft ? facebook::react::LayoutDirection::RightToLeft
                                                                   : facebook::react::LayoutDirection::LeftToRight,
                                  .swapLeftAndRightInRightToLeft =
                                      isRightToLeft && choices_.swapLeftAndRightInRightToLeft};
}

void I18nModel::choose(bool Choices::*choice, std::string_view key, bool value) {
    store_->set(std::string(kDatabaseName), {{std::string(key), std::string(value ? kTrue : kFalse)}});

    const std::scoped_lock lock(mutex_);

    choices_.*choice = value;
    hasPendingChange_ = true;
    FrameWake::shared().signal();
}

bool I18nModel::isRightToLeftLocked() const {
    return choices_.forceRightToLeft || (choices_.allowRightToLeft && isRightToLeftLanguage(localeIdentifier_));
}

} // namespace react_native_linux
