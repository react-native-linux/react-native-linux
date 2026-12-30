#include "ExpoLocalizationModule.h"

#include "I18n.h"
#include "Intl.h"

#include <ReactCommon/TurboModule.h>
#include <algorithm>
#include <array>
#include <jsi/jsi.h>
#include <memory>
#include <string>
#include <string_view>
#include <unicode/calendar.h>
#include <unicode/dcfmtsym.h>
#include <unicode/dtptngen.h>
#include <unicode/numberformatter.h>
#include <unicode/ucurr.h>
#include <unicode/uloc.h>
#include <unicode/ulocdata.h>
#include <utility>

#include <react/bridging/EventEmitter.h>

namespace react_native_linux {
namespace {

namespace jsi = facebook::jsi;
using facebook::react::TurboModule;
using Symbols = icu::DecimalFormatSymbols;

icu::Locale categoryLocale(const char* category) {
    auto name = localeFromEnvironment(category);
    if (name.empty() || name == "C" || name == "POSIX") {
        return icu::Locale::getUS();
    }
    std::ranges::replace(name, '_', '-');
    UErrorCode status = U_ZERO_ERROR;
    auto locale = icu::Locale::forLanguageTag(name, status);
    locale.canonicalize(status);
    return U_FAILURE(status) || locale.isBogus() ? icu::Locale::getUS() : locale;
}

std::string utf8(const icu::UnicodeString& value) {
    std::string text;
    return value.toUTF8String(text);
}

struct Currency {
    std::string code;
    std::string symbol;
};

Currency currency(const icu::Locale& locale) {
    UErrorCode status = U_ZERO_ERROR;
    std::array<UChar, 4> code{};
    const auto length = ucurr_forLocale(locale.getName(), code.data(), code.size(), &status);
    if (length != 3 || std::u16string_view(code.data(), 3) == u"XXX") {
        return {};
    }
    int32_t size = 0;
    const auto* name = ucurr_getName(code.data(), locale.getName(), UCURR_SYMBOL_NAME, nullptr, &size, &status);
    if (U_FAILURE(status) || name == nullptr) {
        return {};
    }
    return {utf8(icu::UnicodeString(code.data(), length)), utf8(icu::UnicodeString(name, size))};
}

std::string temperatureUnit(const icu::Locale& locale, UErrorCode& status) {
    if (!*locale.getCountry()) {
        return {};
    }
    const auto celsius = icu::number::NumberFormatter::withLocale(locale).unit(icu::MeasureUnit::getCelsius());
    const auto weather = celsius.usage("weather").formatInt(0, status);
    const std::string unit = weather.getOutputUnit(status).getIdentifier();
    return unit == "celsius" || unit == "fahrenheit" ? unit : "";
}

jsi::Value getLocales(jsi::Runtime& runtime, TurboModule&, const jsi::Value*, size_t) {
    UErrorCode status = U_ZERO_ERROR;
    const auto language = categoryLocale("LC_MESSAGES");
    const auto region = categoryLocale("LC_MONETARY");
    const auto money = currency(region);
    const auto languageMoney = currency(language);
    const Symbols numbers(categoryLocale("LC_NUMERIC"), status);
    const auto units = categoryLocale("LC_MEASUREMENT");
    const auto measurement = ulocdata_getMeasurementSystem(units.getName(), &status);
    const auto temperature = temperatureUnit(units, status);
    const auto tag = language.toLanguageTag<std::string>(status);
    if (U_FAILURE(status)) {
        throw jsi::JSError(runtime, u_errorName(status));
    }

    jsi::Object result(runtime);
    const auto set = [&](const char* name, const std::string& value) {
        result.setProperty(runtime, name,
                           value.empty() ? jsi::Value::null()
                                         : jsi::Value(jsi::String::createFromUtf8(runtime, value)));
    };
    set("languageTag", tag);
    set("languageCode", language.getLanguage());
    set("languageScriptCode", language.getScript());
    set("regionCode", *region.getCountry() ? region.getCountry() : language.getCountry());
    set("languageRegionCode", language.getCountry());
    set("textDirection", language.isRightToLeft() ? "rtl" : "ltr");
    set("currencyCode", money.code);
    set("currencySymbol", money.symbol);
    set("languageCurrencyCode", languageMoney.code);
    set("languageCurrencySymbol", languageMoney.symbol);
    set("decimalSeparator", utf8(numbers.getSymbol(Symbols::kDecimalSeparatorSymbol)));
    set("digitGroupingSeparator", utf8(numbers.getSymbol(Symbols::kGroupingSeparatorSymbol)));
    set("measurementSystem", measurement == UMS_US ? "us" : measurement == UMS_UK ? "uk" : "metric");
    set("temperatureUnit", temperature);
    return jsi::Array::createWithElements(runtime, std::move(result));
}

jsi::Value getCalendars(jsi::Runtime& runtime, TurboModule&, const jsi::Value*, size_t) {
    UErrorCode status = U_ZERO_ERROR;
    const auto locale = categoryLocale("LC_TIME");
    const std::unique_ptr<icu::Calendar> calendar(icu::Calendar::createInstance(locale, status));
    const std::unique_ptr<icu::DateTimePatternGenerator> patterns(
        icu::DateTimePatternGenerator::createInstance(locale, status));
    if (U_FAILURE(status)) {
        throw jsi::JSError(runtime, u_errorName(status));
    }

    const auto cycle = patterns->getDefaultHourCycle(status);
    const auto* type = uloc_toUnicodeLocaleType("calendar", calendar->getType());
    jsi::Object result(runtime);
    result.setProperty(runtime, "calendar",
                       type ? jsi::Value(jsi::String::createFromAscii(runtime, type)) : jsi::Value::null());
    result.setProperty(runtime, "timeZone", jsi::String::createFromUtf8(runtime, defaultIntlTimeZone()));
    result.setProperty(runtime, "uses24hourClock", cycle == UDAT_HOUR_CYCLE_23 || cycle == UDAT_HOUR_CYCLE_24);
    result.setProperty(runtime, "firstWeekday", static_cast<int>(calendar->getFirstDayOfWeek()));
    return jsi::Array::createWithElements(runtime, std::move(result));
}

class ExpoLocalizationModule final : public TurboModule {
public:
    explicit ExpoLocalizationModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker)
        : TurboModule("ExpoLocalization", std::move(jsInvoker)) {
        methodMap_["getLocales"] = {0, &getLocales};
        methodMap_["getCalendars"] = {0, &getCalendars};
        eventEmitterMap_["onLocaleSettingsChanged"] = std::make_shared<facebook::react::AsyncEventEmitter<>>();
        eventEmitterMap_["onCalendarSettingsChanged"] = std::make_shared<facebook::react::AsyncEventEmitter<>>();
    }
};

} // namespace

std::shared_ptr<facebook::react::TurboModule>
makeExpoLocalizationModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker) {
    return std::make_shared<ExpoLocalizationModule>(std::move(jsInvoker));
}

} // namespace react_native_linux
