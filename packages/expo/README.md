# @react-native-linux/expo

The [Linux resolver](../cli/src/package-overlays.ts) installs Expo's JavaScript polyfill and connects
Expo packages to C++ TurboModules under their native module names, following
[ADR-0004](../../docs/adr/0004-expo-javascript-runs-unmodified-over-the-native-module-seam.md).
The [polyfill](../core/src-linux/expo-modules-core/polyfill/index.linux.ts) returns `null` for unlinked views.
An Expo package can import successfully even when its native view is missing.

**Fetch requires `ReadableStream`.** Use `expo/metro-config` for Expo's stream polyfill.
Without it, FormData requests and response readers such as `response.json()` can fail
([#687](https://github.com/react-native-linux/react-native-linux/issues/687)).
`EXPO_PUBLIC_USE_RN_FETCH=1` selects React Native's global fetch for bundles served by that Metro process.

| Module | Written against | Seam or alias | Native module | Answers |
| --- | --- | --- | --- | --- |
| `expo` | 58.1.4 | seam | `ExpoFetchModule` | `registerRootComponent` and `Expo.fx` run unmodified; the global `fetch` and `expo/fetch` are upstream's, over `NativeRequest` and `NativeResponse` built by `makeSharedObjectClass` (#673): libcurl transfers off the JavaScript thread, a streamed body delivered chunk by chunk as it arrives, `cancel` on abort, the `follow`, `manual` and `error` redirect modes, and `file://` URLs answering 200, or 404 when unreadable, as upstream's Android module does; no timeout, `credentials` is not read, and `Response.blob()` rejects because React Native's `BlobModule` is absent |
| `expo-application` | 58.1.2 | seam | `ExpoApplication` | `applicationId`, `applicationName`, `nativeApplicationVersion` and `nativeBuildVersion` are `null` until a `linux` build embeds them (#648); the installation-time, referrer, vendor-id and store queries are not answered, so upstream rejects them with `ERR_UNAVAILABLE` |
| `expo-asset` | 58.0.21 | seam | `ExpoAsset` | `downloadAsync` resolves a `file://` URL unchanged, decodes a base64 `data:` URL, and downloads any other once, off the JavaScript thread and following redirects, into `$XDG_CACHE_HOME/<app-id>/expo-asset`, as upstream's iOS module does |
| `expo-blur` | 58.0.5 | seam | `ExpoBlur` | [BlurView](#blurview) blurs earlier paint in the window and applies the requested tint and intensity. |
| `expo-clipboard` | 58.0.4 | seam | `ExpoClipboard` | `setStringAsync`, `getStringAsync` and `hasStringAsync` share the text field's Wayland clipboard. The [Expo scenario](e2e/expo-clipboard.json) checks a round trip in the app. [TextInput](../core/e2e/text-input-system-clipboard.json) tests transfer with another client. The clipboard holds plain text only, so a `preferredFormat` of `html` reads that text and an `inputFormat` of `html` rejects; the URL and image methods are not answered, so upstream rejects them with `ERR_UNAVAILABLE`; `addClipboardListener` throws until the clipboard reports changes (#278); `ClipboardPasteButton` is iOS-only upstream |
| `expo-constants` | 58.0.16 | seam | `ExponentConstants` | every required `NativeConstants` field for a bare desktop app; `deviceName` is the host name; `manifest`, and so `expoConfig`, is the `app.config` upstream's `scripts/getAppConfig.js` wrote into the application's assets directory, which the CLI's `embedExpoAppAssets` writes and `rnl_window` reads beside a bundle file or from `--assets` for a bundle Metro serves (#696); `systemFonts` is empty; `getWebViewUserAgentAsync` resolves `null` |
| `expo-crypto` | 58.0.9 | seam | `ExpoCrypto`, `ExpoCryptoAES` | over the system libcrypto (#276): `digest` and `digestStringAsync` for MD5 and SHA-1, -256, -384 and -512 in hex or base64, `getRandomBytes`, `getRandomBytesAsync` and `getRandomValues` from `RAND_bytes`, and a version 4 `randomUUID`; MD2 and MD4 throw, because OpenSSL keeps them in its legacy provider; `ExpoCryptoAES` has only the `EncryptionKey` and `SealedData` classes the entry extends, which throw when constructed, so AES is not available |
| `expo-device` | 58.0.5 | seam | `ExpoDevice` | the machine: `manufacturer` and `modelName` from `/sys/class/dmi/id`, `osName`, `osVersion` and `osBuildId` from `os-release`, `osInternalBuildId` and `supportedCpuArchitectures` from `uname`, `totalMemory`, the host name as `deviceName`, and `DeviceType.DESKTOP` as the `deviceType` constant; `brand`, `modelId` and `deviceYearClass` are `null`; `getDeviceTypeAsync`, `getUptimeAsync`, `isRootedExperimentalAsync` and the Android-only queries are not answered, so upstream rejects them with `ERR_UNAVAILABLE` |
| `expo-document-picker` | 58.0.4 | seam | `ExpoDocumentPicker` | `getDocumentAsync` asks the FileChooser portal, in a dialog with no parent window, so not modal; `base64` is ignored |
| `expo-file-system` | 58.0.18 | seam | `FileSystem` | `File`, `Directory` and `Paths` over `makeSharedObjectClass` (#663): `Paths.document` is `$XDG_DATA_HOME/<app-id>/Documents`, `Paths.cache` is `$XDG_CACHE_HOME/<app-id>`; existence, size, create, delete, text, base64 and bytes reads and writes, copy, move and listing, with the asynchronous methods' file work on a worker thread; file handles, downloads, uploads, watching, digests, pickers and previews are absent; `Paths.join` needs the WHATWG `URL` `expo`'s runtime installs |
| `expo-font` | 58.0.12 | seam | `ExpoFontLoader` | `loadAsync` and `loadFontFamilyAsync` register the downloaded font file into the application fonts of #70, and `getLoadedFonts`, which `isLoaded` reads, lists every name they resolve by; a family registers every face or none; a face's `weight` and `style` are the ones its file declares, and a variable font draws its default instance (#698); the web-only `unloadAsync`, `unloadAllAsync` and server resources are not answered, so upstream throws `UnavailabilityError` |
| `expo-haptics` | 58.0.7 | shimmed | `ExpoHaptics` | impact, notification and selection resolve without vibration, as on a desktop browser without a vibrator. The Android-only call returns early upstream. |
| `expo-image` | 58.0.19 | seam | `ExpoImage` | registered so the package imports (#273); it answers no method yet, so upstream's `Image.prefetch`, `loadAsync` and cache methods, which call the module without checking, throw `TypeError`; the `ExpoImage` view is not registered, so it mounts as the unregistered fallback after upstream's warning and draws no image |
| `expo-image-manipulator` | 58.0.16 | stand-in | `ExpoImageManipulator` | The package loads. Manipulating an image fails with `ERR_UNAVAILABLE` (#650). |
| `expo-image-picker` | 58.0.10 | stand-in | `ExponentImagePicker` | Permission queries and requests report denied, launches reject with `ERR_UNAVAILABLE`, and the upstream pending result is null (#275). |
| `expo-linking` | 58.0.17 | seam | `ExpoLinking` | `getLinkingURL` is the URL that last activated the app, the state React Native's `Linking` reads; `onURLReceived` delivers a later activation as `{ url }`; `clearInitialURL` is not answered, so it is the no-op it is on web; `createURL` answers from the embedded app config's `scheme`, for a bundle file and a bundle Metro serves alike |
| `expo-localization` | 58.0.5 | seam | `ExpoLocalization` | ICU reads one locale and calendar with the process time zone. Each POSIX category respects its override and defaults to US English for C, POSIX or unset settings. The module ignores `LANGUAGE`. Hooks have no live updates. Config plugin flags `supportsRTL` and `forcesRTL` have no effect on Linux. |
| `expo-notifications` | 58.1.12 | seam | the ten modules its index requires as it is imported (#274) | local notifications: `scheduleNotificationAsync` with a `null`, non-repeating `timeInterval` or `date` trigger delivers the notification, emits it to `addNotificationReceivedListener`, offers it to the `setNotificationHandler` handler (upstream's default one until the app passes `null`), and shows it through `org.freedesktop.Notifications` with a `default` action when the handler's behavior shows a banner or list entry, or when the handler does not answer in 3 seconds; a click is the `addNotificationResponseReceivedListener` response and the last response; `dismissAllNotificationsAsync` closes what is shown; permissions are `granted` while a daemon answers on the session bus and `undetermined` otherwise; D-Bus calls run on a worker and give up after 5 seconds; any other trigger (a repeating one, `daily`, `weekly`, `yearly`, `calendar`) rejects `scheduleNotificationAsync` with a plain error naming it, not `ERR_UNAVAILABLE`; a `date` trigger counts down on the monotonic clock, so time the machine spends suspended delays it by as long. Not answered, so upstream throws `UnavailabilityError` (`ERR_UNAVAILABLE`): push tokens (`getDevicePushTokenAsync`, and so `getExpoPushTokenAsync`), badges, categories, background tasks, server registration, cancelling, listing and the single-notification presenter calls; Android channels are Android-only upstream |
| `expo-network` | 58.0.6 | seam | `ExpoNetwork` | `getNetworkStateAsync` resolves `{ type: 'UNKNOWN' }` until the NetworkMonitor portal is read (#648); a listener subscribes and is never called while the state stays unknown; the IP-address and airplane-mode queries reject with `ERR_UNAVAILABLE` |
| `expo-screen-capture` | 58.0.6 | shimmed | `ExpoScreenCapture` | unavailable on Wayland. Listeners can subscribe and unsubscribe but receive no screenshot events. Both permission queries report denied. Capture and app-switcher protection calls reject with `ERR_UNAVAILABLE`. |
| `expo-secure-store` | 58.0.4 | seam | `ExpoSecureStore` | the asynchronous and synchronous get and set and the asynchronous delete (#270), off the JavaScript thread, store in the desktop keyring through the freedesktop Secret Service (gnome-keyring, KWallet) as items of the default collection keyed by application id, `keychainService` (default `app`, as on iOS) and key, unlocking a locked collection through the keyring's own prompt; when the session bus has no Secret Service, values go instead to files under `$XDG_DATA_HOME/<app-id>/SecureStore`, sealed with AES-256-GCM under a key derived from `/etc/machine-id`, the user id and the application id, and the window says so on standard error. **That fallback protects a copied file only: any code running as the same user can derive the key and read every value.** A keyring that is there but fails or does not answer within 10 s fails the call rather than falling back, and a keyring prompt left unanswered for 60 s is dismissed and rejects the call. The store is chosen once per instance and the two never share values, so a value stored in one is neither found nor deleted while the other is in use, as when an app launched from a desktop session is later launched over SSH; `keychainAccessible`, `accessGroup`, `authenticationPrompt` and `requireConfirmation` are ignored; `canUseBiometricAuthentication` is `false`, and a set with `requireAuthentication` rejects rather than storing without it |
| `expo-sqlite` | 58.0.15 | seam | `ExpoSQLite` | [Database and statement operations](../core/src/ExpoSQLiteModule.cpp) for T3 Code over the system SQLite: the synchronous and asynchronous forms of creating the database directory, open, close, exec, prepare, transaction state, run, step, get-all, reset, column names and finalize, sharing one FIFO worker, with JavaScript waiting on the synchronous ones. SQL statements and transactions, including exclusive ones, work, and committed data under `$XDG_DATA_HOME/<app-id>/SQLite` persists across reload. No BLOB parameters or results, serialization, sessions, extensions, backup, deletion, asset import, interrupt or change listeners; `NativeDatabase` and `NativeStatement` are not `SharedObject`s (#689) |
| `react-native-share` | 12.3.1 | seam | `RNShare` | `open` asks the OpenURI portal to open one HTTP(S) link or local file (#170). Acceptance resolves with `{success: true, message: "OK"}`. Dismissal after acceptance is unobservable. The chooser receives only the link or file; `title` and `message` are dropped. An unavailable or refusing portal rejects with `not_available`. Text-only, data URLs, multiple attachments and app-specific methods reject with `Not implemented`. |
| `expo-sharing` | 58.0.24 | seam | `ExpoSharing` | `shareAsync` hands a `file://` URL's file to the application the user picks, through the xdg-desktop-portal's `OpenURI.OpenFile` chooser with `ask` set (#744), as a read-only descriptor, off the JavaScript thread; the portal call gives up after 5 s, but the first call also opens the session bus, which sd-bus bounds only at 25 s, so a bus that never answers rejects it after about 30 s; it resolves once the portal accepts the request, without reporting where the file went, as Android's chooser does not; `mimeType`, `dialogTitle` and `UTI` have no portal parameter and are ignored; `isAvailableAsync`, which the mobile modules do not define, answers whether the session bus has a portal serving `OpenURI`, and is `false` without one; nothing shares into a Linux app this way, so `getSharedPayloads` and `getResolvedSharedPayloadsAsync` answer `[]` and `clearSharedPayloads` does nothing |
| `expo-store-review` | 58.0.2 | shimmed | `ExpoStoreReview` | availability and `hasAction` are false. There is no store URL. A direct review request only warns upstream. |

See [surface checks](src) and [Expo scenarios](e2e) for the tested APIs. The [SQLite scenario](e2e/expo-sqlite.json) uses the published `expo-sqlite` 58.0.15 `localStorage`, `kv-store` and database APIs, including an exclusive transaction; the [reload fixture](../core/e2e/expo-sqlite-reload.json) calls the native module directly.

## BlurView

Fabric registers the [native view](../core/src/ExpoBlur.h) for [expo-blur 58.0.5](e2e/expo-blur.json)
in every Linux app. Unknown tints warn and use `default`.

The backdrop includes earlier paint in the same window, including other blurs. The view clips the result
to its rounded bounds and paints its children on top. Opacity below 1 on `BlurView` or an ancestor fades the
blur with the group, over the same backdrop.
Rotated or skewed blurs near a client-drawn title bar can sample the bar. Other blurs clamp at the content edge.
Use React updates for `intensity`. The synchronous animation path (`applyAnimatedProps`) rejects it.

`react-native-screen-chrome`'s native blur view takes a `position` prop, which shares its key with the `position`
style: when both are set on that view, the prop wins and the style is lost.

Intensity defaults to 50 and clamps to 0–100. Zero leaves the backdrop unchanged. Positive values follow
`expo-blur` 58.0.5 on web with 180% saturation and a Gaussian sigma of 0.2 × intensity in logical pixels.
Android's `blurMethod`, deprecated `experimentalBlurMethod`, `blurTarget` and `blurReductionFactor` have no
effect on Linux. `BlurTargetView` is a plain View.

Tints use the package's web colours. Each channel equals the grey value below. Multiply alpha by
intensity / 100. System materials use fixed colours without iOS vibrancy.

| Tint | Grey | Alpha |
| --- | ---: | ---: |
| default, prominent, systemMaterial | 255 | 0.30 |
| dark, systemMaterialDark | 25 | 0.78 |
| light, extraLight, systemMaterialLight, systemUltraThinMaterialLight, systemThickMaterialLight | 249 | 0.78 |
| regular | 179 | 0.82 |
| systemThinMaterial | 199 | 0.97 |
| systemThinMaterialLight | 199 | 0.78 |
| systemChromeMaterial | 255 | 0.75 |
| systemChromeMaterialLight | 255 | 0.97 |
| systemChromeMaterialDark | 0 | 0.75 |
| systemUltraThinMaterial, systemThickMaterial | 191 | 0.44 |
| systemThickMaterialDark | 37 | 0.90 |
| systemThinMaterialDark | 37 | 0.70 |
| systemUltraThinMaterialDark | 37 | 0.55 |
