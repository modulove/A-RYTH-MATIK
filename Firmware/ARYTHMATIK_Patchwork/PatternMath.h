// Euclidean rhythms. Included once, from ARYTHMATIK_Patchwork.ino.
//
// The original filled a bucket: for each step i it added `hits`, and step i played when the
// bucket reached `steps` (then minus `steps`); with rotation r step i played the bit of step
// (i + r) % steps. Here the same hit is worked out for one step on its own, with additions and
// subtractions only (the clock interrupt uses it, so no pattern table is needed):
// after step j the bucket holds ((j + 1) * hits) % steps, and step j played if that is < hits.

// Does step t (0 .. steps - 1) of track ch play?
static bool eucHit(uint8_t ch, uint8_t t) {
  uint8_t n = settings.eucSteps[ch], k = settings.eucHits[ch];
  uint8_t j = t + settings.eucRot[ch];
  if (j >= n) j -= n;
  uint16_t v = (uint16_t)(j + 1) * k;  // at most 16 x 16
  while (v >= n) v -= n;              // at most 16 rounds
  return v < k;
}

// Keeps every track inside the cycle: steps <= LENGTH, hits <= steps, rotation < steps.
static void fixTracks() {
  PatchworkSettings &s = settings;
  for (uint8_t i = 0; i < 6; i++) {
    uint8_t n = s.eucSteps[i];
    if (n > s.eucLen) s.eucSteps[i] = n = s.eucLen;
    if (s.eucHits[i] > n) s.eucHits[i] = n;
    if (s.eucRot[i] >= n) s.eucRot[i] = n - 1;
  }
}
