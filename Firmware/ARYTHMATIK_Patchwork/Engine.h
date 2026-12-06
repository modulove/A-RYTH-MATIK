// Clock, reset and outputs (interrupt side). Included once, from ARYTHMATIK_Patchwork.ino.

// Upside-down panel (module setup): OUT1-3 <-> OUT4-6, LEDs included.
static inline uint8_t panelMask(uint8_t g) {
  return (ms & MS_PANEL) ? ((g << 3) | (g >> 3)) & 0x3F : g;
}

// Six outputs and their LEDs, bit 0 = OUT1 of the panel. FastGPIO writes are single sbi/cbi
// instructions: fast, and safe next to the main loop.
static void writeOutputs(uint8_t g) {
  g = panelMask(g);
  PinOut1::setOutputValue(g & 0x01);
  PinLed1::setOutputValue(g & 0x01);
  PinOut2::setOutputValue(g & 0x02);
  PinLed2::setOutputValue(g & 0x02);
  PinOut3::setOutputValue(g & 0x04);
  PinLed3::setOutputValue(g & 0x04);
  PinOut4::setOutputValue(g & 0x08);
  PinLed4::setOutputValue(g & 0x08);
  PinOut5::setOutputValue(g & 0x10);
  PinLed5::setOutputValue(g & 0x10);
  PinOut6::setOutputValue(g & 0x20);
  PinLed6::setOutputValue(g & 0x20);
}

// The channel LEDs alone (start screen on a silent page).
static void writeLeds(uint8_t g) {
  g = panelMask(g);
  PinLed1::setOutputValue(g & 0x01);
  PinLed2::setOutputValue(g & 0x02);
  PinLed3::setOutputValue(g & 0x04);
  PinLed4::setOutputValue(g & 0x08);
  PinLed5::setOutputValue(g & 0x10);
  PinLed6::setOutputValue(g & 0x20);
}

// Random numbers for RANDOM and the random reset options (xorshift16, interrupts only).
static uint8_t rnd8() {
  uint16_t x = rng;
  x ^= x << 7;
  x ^= x >> 9;
  x ^= x << 8;
  rng = x;
  return x >> 8;
}

static uint8_t rndBelow(uint8_t n) {  // 0 .. n - 1
  return ((uint16_t)rnd8() * n) >> 8;
}

static bool modePage(uint8_t p) {
  return p >= P_SEQ && p <= P_DIV;
}

static bool playing() {
  return modePage(page) && !paused;
}

// The outputs of one step. TRIG: high now, Timer2 ends them 10 ms later (triggers still high from
// a step less than 10 ms ago end with these). GATE: the outputs follow the step.
static void playBits(uint8_t bits) {
  firedMask = bits;
  if (settings.gate) {
    writeOutputs(bits);
    return;
  }
  if (!bits) return;
  uint8_t was = trigMask;
  trigTicks = TRIG_TICKS;
  uint8_t m = was | bits;
  trigMask = m;
  writeOutputs(m);
  if (!was) {  // the tick starts in phase with this step
    TCNT2 = 0;
    TIFR2 = _BV(OCF2A);
    TIMSK2 = _BV(OCIE2A);
  }
}

// One clock step of the page shown: advance (unless armed), work out the outputs, play them.
static void onStep() {
  if (!playing()) return;  // main menu, CONFIG, INSTRUCTIONS, PAUSE: the position stays
  uint8_t p = page, s = stepCount, bits = 0;
  bool adv = !armed;
  armed = false;
  if (p == P_SEQ) {
    uint8_t pg = seqPage;
    if (adv && ++s >= 16) {  // next page: the loop is pages seqOff + 1 .. seqOff + seqLen
      s = 0;
      uint8_t off = settings.seqOff;
      pg = (pg >= off + settings.seqLen) ? off + 1 : pg + 1;
      seqPage = pg;
    }
    uint16_t m = (uint16_t)1 << s;
    const uint16_t *row = settings.seq[pg - 1];
    for (uint8_t ch = 0, bit = 1; ch < 6; ch++, bit <<= 1) {
      if (row[ch] & m) bits |= bit;
    }
  } else if (p == P_EUC) {
    if (adv && ++s >= settings.eucLen) s = 0;  // all tracks start again
    uint8_t mute = settings.eucMute;
    for (uint8_t ch = 0, bit = 1; ch < 6; ch++, bit <<= 1) {
      if (mute & bit) continue;
      uint8_t n = settings.eucSteps[ch], t = s;
      while (t >= n) t -= n;  // the track's step: s % steps
      if (eucHit(ch, t)) bits |= bit;
    }
  } else if (p == P_RND) {
    uint8_t n = settings.ranCh;
    if (adv && ++s >= n) s = 0;
    for (uint8_t ch = 0, bit = 1; ch < n; ch++, bit <<= 1) {
      if (settings.ranMode && ch != s) continue;  // SEQ: one channel per clock
      if (rndBelow(10) < settings.ranProb[ch]) bits |= bit;
    }
  } else {  // P_DIV: each channel counts its own clocks, so every division stays even
    if (adv) {
      if (++s >= 64) s = 0;
      for (uint8_t ch = 0; ch < 6; ch++) {
        if (++divCnt[ch] >= settings.div[ch]) divCnt[ch] = 0;
      }
    }
    for (uint8_t ch = 0, bit = 1; ch < 6; ch++, bit <<= 1) {
      if (!divCnt[ch]) bits |= bit;
    }
  }
  stepCount = s;
  playBits(bits);
  stepTick++;
}

// Internal clock step (Timer1, or at once after RST). The CLK LED lights on every 4th step.
static void internalStep() {
  beat = (beat + 1) & 3;
  onStep();
  PinClkLed::setOutputValue(beat == 0 && playing());
}

// Back to the start: the next clock plays step 1 of the first page of the loop.
static void restart() {
  stepCount = 0;
  seqPage = settings.seqOff + 1;
  for (uint8_t ch = 0; ch < 6; ch++) divCnt[ch] = 0;
  armed = true;
}

static void onReset() {
  if (paused) return;  // (as the original)
  uint8_t p = page, m = settings.resetMode;
  if (p != P_SEQ && m > R_STEP_BACK) m = R_RST;
  if (p == P_DIV && m > R_NONE) m = R_RST;
  if (!modePage(p) && m != R_RST) return;  // menu pages: only RST (back to the start)
  uint8_t len = (p == P_SEQ) ? 16 : (p == P_EUC) ? settings.eucLen : settings.ranCh;
  switch (m) {
    case R_NONE:
      return;
    case R_STEP_RANDOM:  // a random step, played by the next clock
      stepCount = rndBelow(len);
      armed = true;
      break;
    case R_STEP_BACK: {  // one step back: the next clock plays the same step again
      uint8_t s = stepCount;
      if (s > len) s = len;
      stepCount = (s ? s : len) - 1;
      break;
    }
    case R_BAR_RANDOM:  // STEP SEQ: the start of a random bar (steps 1, 5, 9, 13)
      stepCount = rndBelow(4) << 2;
      armed = true;
      break;
    case R_PAGE_RANDOM:  // STEP SEQ: step 1 of a random page of the loop
      seqPage = settings.seqOff + 1 + rndBelow(settings.seqLen);
      stepCount = 0;
      armed = true;
      break;
    default:
      restart();
      if (settings.clkInt && modePage(p)) {  // internal clock: step 1 now, the clock starts over
        TCNT1 = 0;
        TIFR1 = _BV(OCF1A);
        beat = 3;
        internalStep();
      }
      break;
  }
  stepTick++;
}

// libmodulove's ISR(PCINT0_vect) calls this on every pin change of CLK or RST.
void onInputChange() {
  uint8_t pins = PINB;
  uint8_t rose = pins & ~pinsPrev;
  uint8_t changed = pins ^ pinsPrev;
  pinsPrev = pins;
  uint8_t clkBit = (ms & MS_PANEL) ? _BV(3) : _BV(5);  // upside down: CLK in D11 = PB3, RST in D13 = PB5
  uint8_t rstBit = clkBit ^ (_BV(3) | _BV(5));
  bool ext = !settings.clkInt;
  if (ext && (changed & clkBit)) PinClkLed::setOutputValue(pins & clkBit);  // CLK LED mirrors CLK in
  if (rose & rstBit) onReset();  // reset first: a clock edge in the same interrupt plays step 1
  if (rose & clkBit) {
    uint32_t now = micros();
    uint32_t d = now - lastClkUs;
    extPeriod = (d < EXT_TIMEOUT_US) ? (uint16_t)(d >> 5) : 0;
    lastClkUs = now;
    if (ext) {
      stepTick++;  // (the incoming tempo is shown on every page)
      onStep();
    }
  }
}

// Internal clock: one compare match per step. Timer1 always runs; it plays only with CLK = INT.
ISR(TIMER1_COMPA_vect) {
  if (settings.clkInt) internalStep();
}

// End of the 10 ms triggers; then the tick stops.
ISR(TIMER2_COMPA_vect) {
  if (trigTicks && --trigTicks) return;
  trigMask = 0;
  writeOutputs(0);
  TIMSK2 = 0;
}

static uint16_t tempoTop(uint8_t bpm) {
  return (uint16_t)(T1_STEP_TICKS_1BPM / bpm - 1);
}

// Start Timer1 (internal clock), Timer2 (trigger ends) and the CLK/RST handler.
static void startClock() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TCCR1A = 0;  // Arduino set Timer1 up for PWM on D9/D10; Patchwork doesn't use analogWrite()
    TCCR1B = 0;
    TCNT1 = 0;
    OCR1A = tempoTop(settings.bpm);
    TIFR1 = _BV(OCF1A);
    TIMSK1 = _BV(OCIE1A);
    TCCR1B = _BV(WGM12) | T1_CS;  // CTC, TOP = OCR1A
    TIMSK2 = 0;  // Timer2: CTC tick, its interrupt is on only while a trigger is high
    TCCR2A = _BV(WGM21);
    TCCR2B = T2_CS_BITS;
    OCR2A = T2_OCR;
    TCNT2 = 0;
    pinsPrev = PINB;
    hw.AttachClockHandler(onInputChange);  // libmodulove calls it on every CLK/RST pin change
  }
}

static void applyTempo() {
  uint16_t top = tempoTop(settings.bpm);
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    OCR1A = top;
    if (TCNT1 > top) TCNT1 = 0;  // past the new TOP it would count up to 0xFFFF first
  }
}

// All outputs low now (page change, PAUSE, TRIG <-> GATE).
static void allLow() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TIMSK2 = 0;
    trigMask = 0;
    firedMask = 0;
    writeOutputs(0);
  }
}

// Incoming tempo in BPM (CLK = 16th notes), 0 = no clock in the last 2 s.
static uint16_t extBpm() {
  uint16_t p;
  uint32_t last;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    p = extPeriod;
    last = lastClkUs;
  }
  if (!p || micros() - last >= EXT_TIMEOUT_US) return 0;
  uint32_t b = (15000000UL / 32 + p / 2) / p;
  return (b > 999) ? 999 : b;
}
