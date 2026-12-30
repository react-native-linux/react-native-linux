const reportDisabledState = (onSuccess: (enabled: boolean) => void, _onError: (error: unknown) => void): void =>
  onSuccess(false);
const ignoreCommand = (..._parameters: readonly unknown[]): void => {
  // Linux has no AT-SPI bridge.
};

const NativeAccessibilityManager = {
  announceForAccessibility: ignoreCommand,
  announceForAccessibilityWithOptions: ignoreCommand,
  getCurrentBoldTextState: reportDisabledState,
  getCurrentDarkerSystemColorsState: reportDisabledState,
  getCurrentGrayscaleState: reportDisabledState,
  getCurrentInvertColorsState: reportDisabledState,
  getCurrentPrefersCrossFadeTransitionsState: reportDisabledState,
  getCurrentReduceMotionState: reportDisabledState,
  getCurrentReduceTransparencyState: reportDisabledState,
  getCurrentVoiceOverState: reportDisabledState,
  setAccessibilityContentSizeMultipliers: ignoreCommand,
  setAccessibilityFocus: ignoreCommand,
};

export default NativeAccessibilityManager;
