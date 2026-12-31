const NORMAL_RATE = 0.998;
const FAST_RATE = 0.99;

/** Upstream selects per platform and has no Linux entry. These are its iOS rates, whose curve `ScrollPhysics` follows. */
const processDecelerationRate = (decelerationRate: number | "fast" | "normal"): number => {
  if (decelerationRate === "normal") {
    return NORMAL_RATE;
  }

  return decelerationRate === "fast" ? FAST_RATE : decelerationRate;
};

export default processDecelerationRate;
