#include "../ScopedEnvironment.h"
#include "OnJavaScriptThread.h"
#include "ReactHost.h"

#include <cxxreact/JSBigString.h>
#include <folly/dynamic.h>
#include <folly/json.h>
#include <gtest/gtest.h>
#include <memory>
#include <stdexcept>
#include <string>

namespace react_native_linux {
namespace {

folly::dynamic readSettings(const std::string& extra = "") {
    ReactHost host;
    const auto source = R"JS(
try {
  const localization = globalThis.nativeModuleProxy.ExpoLocalization;
  )JS" + extra + R"JS(
  globalThis.trace = JSON.stringify({...localization.getLocales()[0], ...localization.getCalendars()[0]});
} catch (error) {
  globalThis.trace = "ExpoLocalization failed with " + String(error);
}
)JS";
    host.loadScript(std::make_unique<facebook::react::JSBigStdString>(source), "ExpoLocalizationTest.js");
    const auto result = awaitGlobalString(host, "trace");
    if (!result.starts_with("{")) {
        throw std::runtime_error(result);
    }
    EXPECT_FALSE(host.hasReportedFatalError());
    return folly::parseJson(result);
}

TEST(ExpoLocalizationTest, RemovesBothSettingsSubscriptions) {
    EXPECT_NO_THROW(readSettings(R"JS(
  localization.onLocaleSettingsChanged(() => {}).remove();
  localization.onCalendarSettingsChanged(() => {}).remove();
)JS"));
}

TEST(ExpoLocalizationTest, ResolvesTheUsersLocaleCategoriesWithoutInstalledLocales) {
    const ScopedEnvironment lang("LANG", nullptr);
    const ScopedEnvironment messages("LC_MESSAGES", nullptr);
    const ScopedEnvironment all("LC_ALL", nullptr);
    const ScopedEnvironment unsetTime("LC_TIME", nullptr);
    const ScopedEnvironment unsetMeasurement("LC_MEASUREMENT", nullptr);
    const ScopedEnvironment unsetMoney("LC_MONETARY", nullptr);
    const ScopedEnvironment unsetNumeric("LC_NUMERIC", nullptr);
    for (const char* locale : {static_cast<const char*>(nullptr), "C", "POSIX", "C.UTF-8", "en_US.UTF-8",
                               "notalocalename", "12345", "fr_12", "!!!", "/bad/locale", "en/bad"}) {
        const ScopedEnvironment overrideLocale("LC_ALL", locale);
        const auto english = readSettings();
        EXPECT_EQ(english.at("languageTag"), "en-US");
        EXPECT_EQ(english.at("languageCode"), "en");
        EXPECT_EQ(english.at("textDirection"), "ltr");
        EXPECT_EQ(english.at("currencyCode"), "USD");
        EXPECT_EQ(english.at("temperatureUnit"), "fahrenheit");
        EXPECT_EQ(english.at("languageCurrencySymbol"), "$");
        EXPECT_EQ(english.at("digitGroupingSeparator"), ",");
        EXPECT_EQ(english.at("measurementSystem"), "us");
        EXPECT_EQ(english.at("uses24hourClock"), false);
    }

    {
        const ScopedEnvironment chhattisgarhi("LC_ALL", "hne_IN");
        const auto locale = readSettings();
        EXPECT_EQ(locale.at("languageTag"), "hne-IN");
        EXPECT_EQ(locale.at("currencyCode"), "INR");
    }
    {
        const ScopedEnvironment belize("LC_ALL", "en_BZ");
        const auto locale = readSettings();
        EXPECT_EQ(locale.at("measurementSystem"), "metric");
        EXPECT_EQ(locale.at("temperatureUnit"), "fahrenheit");
    }
    {
        const ScopedEnvironment kelvin("LC_ALL", "en-US-u-mu-kelvin");
        EXPECT_TRUE(readSettings().at("temperatureUnit").isNull());
    }
    {
        const ScopedEnvironment antarctica("LC_MONETARY", "en_AQ");
        const auto locale = readSettings();
        EXPECT_TRUE(locale.at("currencyCode").isNull());
        EXPECT_TRUE(locale.at("currencySymbol").isNull());
    }
    {
        const ScopedEnvironment legacy("LC_ALL", "iw_IL");
        const auto hebrew = readSettings();
        EXPECT_EQ(hebrew.at("languageTag"), "he-IL");
        EXPECT_EQ(hebrew.at("languageCode"), "he");
    }
    {
        const ScopedEnvironment script("LC_ALL", "sd_IN@devanagari");
        const auto sindhi = readSettings();
        EXPECT_EQ(sindhi.at("languageScriptCode"), "Deva");
        EXPECT_EQ(sindhi.at("textDirection"), "ltr");
    }
    {
        const ScopedEnvironment noRegion("LC_ALL", "eo");
        const auto locale = readSettings();
        EXPECT_TRUE(locale.at("temperatureUnit").isNull());
        EXPECT_TRUE(locale.at("regionCode").isNull());
    }

    const ScopedEnvironment german("LANG", "de_AT.UTF-8");
    const auto austria = readSettings();
    EXPECT_EQ(austria.at("regionCode"), "AT");
    EXPECT_EQ(austria.at("currencySymbol"), "€");
    EXPECT_EQ(austria.at("currencyCode"), "EUR");
    EXPECT_EQ(austria.at("decimalSeparator"), ",");
    EXPECT_EQ(austria.at("measurementSystem"), "metric");
    EXPECT_EQ(austria.at("temperatureUnit"), "celsius");
    EXPECT_FALSE(austria.at("timeZone").asString().empty());
    EXPECT_EQ(austria.at("uses24hourClock"), true);
    EXPECT_EQ(austria.at("firstWeekday"), 2);

    {
        const ScopedEnvironment portableMessages("LC_MESSAGES", "C");
        const auto portable = readSettings();
        EXPECT_EQ(portable.at("languageTag"), "en-US");
        EXPECT_EQ(portable.at("measurementSystem"), "metric");
        EXPECT_EQ(portable.at("uses24hourClock"), true);
    }
    {
        const ScopedEnvironment esperanto("LC_MESSAGES", "eo");
        const auto language = readSettings();
        EXPECT_TRUE(language.at("languageCurrencyCode").isNull());
        EXPECT_TRUE(language.at("languageCurrencySymbol").isNull());
        EXPECT_TRUE(language.at("languageRegionCode").isNull());
        EXPECT_EQ(language.at("regionCode"), "AT");
    }
    const ScopedEnvironment arabic("LC_MESSAGES", "ar_EG.UTF-8");
    const ScopedEnvironment clock("LC_TIME", "en_US.UTF-8");
    const ScopedEnvironment measurement("LC_MEASUREMENT", "en_US.UTF-8");
    const ScopedEnvironment numeric("LC_NUMERIC", "en_US.UTF-8");
    const auto mixed = readSettings();
    EXPECT_EQ(mixed.at("languageCode"), "ar");
    EXPECT_EQ(mixed.at("decimalSeparator"), ".");
    EXPECT_EQ(mixed.at("textDirection"), "rtl");
    EXPECT_EQ(mixed.at("measurementSystem"), "us");
    EXPECT_EQ(mixed.at("currencyCode"), "EUR");
    EXPECT_EQ(mixed.at("languageCurrencyCode"), "EGP");
    EXPECT_EQ(mixed.at("uses24hourClock"), false);
    EXPECT_EQ(mixed.at("regionCode"), "AT");
    EXPECT_EQ(mixed.at("languageRegionCode"), "EG");
    EXPECT_EQ(mixed.at("firstWeekday"), 1);

    {
        const ScopedEnvironment noRegion("LC_MONETARY", "de");
        const auto locale = readSettings();
        EXPECT_EQ(locale.at("regionCode"), "EG");
        EXPECT_TRUE(locale.at("currencyCode").isNull());
        EXPECT_TRUE(locale.at("currencySymbol").isNull());
    }
    {
        const ScopedEnvironment britain("LC_MEASUREMENT", "cy_GB.UTF-8");
        EXPECT_EQ(readSettings().at("measurementSystem"), "uk");
    }
    {
        const ScopedEnvironment latin("LC_MESSAGES", "sr_RS.UTF-8@latin");
        const auto serbian = readSettings();
        EXPECT_EQ(serbian.at("languageTag"), "sr-Latn-RS");
        EXPECT_EQ(serbian.at("languageScriptCode"), "Latn");
        EXPECT_EQ(serbian.at("languageCurrencyCode"), "RSD");
    }
    {
        const ScopedEnvironment thai("LC_TIME", "th_TH.UTF-8");
        EXPECT_EQ(readSettings().at("calendar"), "buddhist");
    }
    const ScopedEnvironment egypt("LC_ALL", "ar_EG.UTF-8");
    const auto egyptian = readSettings();
    EXPECT_EQ(egyptian.at("uses24hourClock"), false);
    EXPECT_EQ(egyptian.at("currencyCode"), "EGP");
    EXPECT_EQ(egyptian.at("regionCode"), "EG");
}

} // namespace
} // namespace react_native_linux
