// GridsPattern.h - the drum mode of Mutable Instruments Grids, for the A-RYTH-MATIK.
//
// Copyright 2011 Emilie Gillet (grids/pattern_generator.h, grids/pattern_generator.cc).
// Copyright 2012 Emilie Gillet (grids/resources.cc: the drum map node data).
// Copyright 2009 Emilie Gillet (avrlib/random.h, avrlib/op.h: Random, U8Mix, U8U8MulShift8).
//
// Author: Emilie Gillet (emilie.o.gillet@gmail.com)
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <http://www.gnu.org/licenses/>.
//
// -----------------------------------------------------------------------------
//
// Port for the A-RYTH-MATIK by Modulove (2026), from github.com/pichenettes/eurorack commit
// f4cfa7697095a28d292bff758beb51deb49b5a86 (grids/, and avrlib = pichenettes/avril commit
// 276b2887e4110ca913294fcbb313163dfb28a448). Changes made for the port:
// - Only the drum mode: no Euclidean mode, no clock / bar outputs (output_clock), no settings
//   in the EEPROM here (the firmware keeps its own).
// - PatternGenerator's static class members became plain functions and globals (grids...).
// - The avrlib helpers are written out in C; they give the same results as the AVR assembler
//   versions (and as the C versions in avrlib/op.h).
// - The node data is unchanged (node_0 .. node_24 as gridsNodes[0] .. [24]); drum_map[5][5]
//   holds the node numbers instead of pointers.
// - gridsDrumHits() does ReadDrumMap() and the level rule of EvaluateDrums() for the three
//   parts in one go (the four nodes around X / Y are looked up once).
// The pattern logic itself (interpolation, perturbation, fill threshold, accent rule, pulse and
// step counters) is the original's.

#pragma once
#include <stdint.h>
#include <avr/pgmspace.h>

#define GRIDS_PARTS 3            // kNumParts: BD, SD, HH
#define GRIDS_STEPS 32           // kStepsPerPattern
#define GRIDS_PULSES_PER_STEP 3  // kPulsesPerStep: 24 ppqn, 8 steps per quarter note
#define GRIDS_ACCENT_LEVEL 192   // EvaluateDrums(): a hit above this level is accented
#define GRIDS_SWING_MAX 42       // swing_amount() <= U8U8MulShift8(255, 43)

// node_0 .. node_24 of grids/resources.cc, unchanged: 3 parts (BD, SD, HH) x 32 steps each.
const uint8_t gridsNodes[25][96] PROGMEM = {
  {  // node_0
    255,   0,   0,   0,   0,   0, 145,   0,   0,   0,   0,   0, 218,   0,   0,   0,
     72,   0,  36,   0, 182,   0,   0,   0, 109,   0,   0,   0,  72,   0,   0,   0,
     36,   0, 109,   0,   0,   0,   8,   0, 255,   0,   0,   0,   0,   0,  72,   0,
      0,   0, 182,   0,   0,   0,  36,   0, 218,   0,   0,   0, 145,   0,   0,   0,
    170,   0, 113,   0, 255,   0,  56,   0, 170,   0, 141,   0, 198,   0,  56,   0,
    170,   0, 113,   0, 226,   0,  28,   0, 170,   0, 113,   0, 198,   0,  85,   0,
  },
  {  // node_1
    229,   0,  25,   0, 102,   0,  25,   0, 204,   0,  25,   0,  76,   0,   8,   0,
    255,   0,   8,   0,  51,   0,  25,   0, 178,   0,  25,   0, 153,   0, 127,   0,
     28,   0, 198,   0,  56,   0,  56,   0, 226,   0,  28,   0, 141,   0,  28,   0,
     28,   0, 170,   0,  28,   0,  28,   0, 255,   0, 113,   0,  85,   0,  85,   0,
    159,   0, 159,   0, 255,   0,  63,   0, 159,   0, 159,   0, 191,   0,  31,   0,
    159,   0, 127,   0, 255,   0,  31,   0, 159,   0, 127,   0, 223,   0,  95,   0,
  },
  {  // node_2
    255,   0,   0,   0, 127,   0,   0,   0,   0,   0, 102,   0,   0,   0, 229,   0,
      0,   0, 178,   0, 204,   0,   0,   0,  76,   0,  51,   0, 153,   0,  25,   0,
      0,   0, 127,   0,   0,   0,   0,   0, 255,   0, 191,   0,  31,   0,  63,   0,
      0,   0,  95,   0,   0,   0,   0,   0, 223,   0,   0,   0,  31,   0, 159,   0,
    255,   0,  85,   0, 148,   0,  85,   0, 127,   0,  85,   0, 106,   0,  63,   0,
    212,   0, 170,   0, 191,   0, 170,   0,  85,   0,  42,   0, 233,   0,  21,   0,
  },
  {  // node_3
    255,   0, 212,   0,  63,   0,   0,   0, 106,   0, 148,   0,  85,   0, 127,   0,
    191,   0,  21,   0, 233,   0,   0,   0,  21,   0, 170,   0,   0,   0,  42,   0,
      0,   0,   0,   0, 141,   0, 113,   0, 255,   0, 198,   0,   0,   0,  56,   0,
      0,   0,  85,   0,  56,   0,  28,   0, 226,   0,  28,   0, 170,   0,  56,   0,
    255,   0, 231,   0, 255,   0, 208,   0, 139,   0,  92,   0, 115,   0,  92,   0,
    185,   0,  69,   0,  46,   0,  46,   0, 162,   0,  23,   0, 208,   0,  46,   0,
  },
  {  // node_4
    255,   0,  31,   0,  63,   0,  63,   0, 127,   0,  95,   0, 191,   0,  63,   0,
    223,   0,  31,   0, 159,   0,  63,   0,  31,   0,  63,   0,  95,   0,  31,   0,
      8,   0,   0,   0,  95,   0,  63,   0, 255,   0,   0,   0, 127,   0,   0,   0,
      8,   0,   0,   0, 159,   0,  63,   0, 255,   0, 223,   0, 191,   0,  31,   0,
     76,   0,  25,   0, 255,   0, 127,   0, 153,   0,  51,   0, 204,   0, 102,   0,
     76,   0,  51,   0, 229,   0, 127,   0, 153,   0,  51,   0, 178,   0, 102,   0,
  },
  {  // node_5
    255,   0,  51,   0,  25,   0,  76,   0,   0,   0,   0,   0, 102,   0,   0,   0,
    204,   0, 229,   0,   0,   0, 178,   0,   0,   0, 153,   0, 127,   0,   8,   0,
    178,   0, 127,   0, 153,   0, 204,   0, 255,   0,   0,   0,  25,   0,  76,   0,
    102,   0,  51,   0,   0,   0,   0,   0, 229,   0,  25,   0,  25,   0, 204,   0,
    178,   0, 102,   0, 255,   0,  76,   0, 127,   0,  76,   0, 229,   0,  76,   0,
    153,   0, 102,   0, 255,   0,  25,   0, 127,   0,  51,   0, 204,   0,  51,   0,
  },
  {  // node_6
    255,   0,   0,   0, 223,   0,   0,   0,  31,   0,   8,   0, 127,   0,   0,   0,
     95,   0,   0,   0, 159,   0,   0,   0,  95,   0,  63,   0, 191,   0,   0,   0,
     51,   0, 204,   0,   0,   0, 102,   0, 255,   0, 127,   0,   8,   0, 178,   0,
     25,   0, 229,   0,   0,   0,  76,   0, 204,   0, 153,   0,  51,   0,  25,   0,
    255,   0, 226,   0, 255,   0, 255,   0, 198,   0,  28,   0, 141,   0,  56,   0,
    170,   0,  56,   0,  85,   0,  28,   0, 170,   0,  28,   0, 113,   0,  56,   0,
  },
  {  // node_7
    223,   0,   0,   0,  63,   0,   0,   0,  95,   0,   0,   0, 223,   0,  31,   0,
    255,   0,   0,   0, 159,   0,   0,   0, 127,   0,  31,   0, 191,   0,  31,   0,
      0,   0,   0,   0, 109,   0,   0,   0, 218,   0,   0,   0, 182,   0,  72,   0,
      8,   0,  36,   0, 145,   0,  36,   0, 255,   0,   8,   0, 182,   0,  72,   0,
    255,   0,  72,   0, 218,   0,  36,   0, 218,   0,   0,   0, 145,   0,   0,   0,
    255,   0,  36,   0, 182,   0,  36,   0, 182,   0,   0,   0, 109,   0,   0,   0,
  },
  {  // node_8
    255,   0,   0,   0, 218,   0,   0,   0,  36,   0,   0,   0, 218,   0,   0,   0,
    182,   0, 109,   0, 255,   0,   0,   0,   0,   0,   0,   0, 145,   0,  72,   0,
    159,   0,   0,   0,  31,   0, 127,   0, 255,   0,  31,   0,   0,   0,  95,   0,
      8,   0,   0,   0, 191,   0,  31,   0, 255,   0,  31,   0, 223,   0,  63,   0,
    255,   0,  31,   0,  63,   0,  31,   0,  95,   0,  31,   0,  63,   0, 127,   0,
    159,   0,  31,   0,  63,   0,  31,   0, 223,   0, 223,   0, 191,   0, 191,   0,
  },
  {  // node_9
    226,   0,  28,   0,  28,   0, 141,   0,   8,   0,   8,   0, 255,   0,   8,   0,
    113,   0,  28,   0, 198,   0,  85,   0,  56,   0, 198,   0, 170,   0,  28,   0,
      8,   0,  95,   0,   8,   0,   8,   0, 255,   0,  63,   0,  31,   0, 223,   0,
      8,   0,  31,   0, 191,   0,   8,   0, 255,   0, 127,   0, 127,   0, 159,   0,
    115,   0,  46,   0, 255,   0, 185,   0, 139,   0,  23,   0, 208,   0, 115,   0,
    231,   0,  69,   0, 255,   0, 162,   0, 139,   0, 115,   0, 231,   0,  92,   0,
  },
  {  // node_10
    145,   0,   0,   0,   0,   0, 109,   0,   0,   0,   0,   0, 255,   0, 109,   0,
     72,   0, 218,   0,   0,   0,   0,   0,  36,   0,   0,   0, 182,   0,   0,   0,
      0,   0, 127,   0, 159,   0, 127,   0, 159,   0, 191,   0, 223,   0,  63,   0,
    255,   0,  95,   0,  31,   0,  95,   0,  31,   0,   8,   0,  63,   0,   8,   0,
    255,   0,   0,   0, 145,   0,   0,   0, 182,   0, 109,   0, 109,   0, 109,   0,
    218,   0,   0,   0,  72,   0,   0,   0, 182,   0,  72,   0, 182,   0,  36,   0,
  },
  {  // node_11
    255,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    255,   0,   0,   0, 218,   0,  72,  36,   0,   0, 182,   0,   0,   0, 145, 109,
      0,   0, 127,   0,   0,   0,  42,   0, 212,   0,   0, 212,   0,   0, 212,   0,
      0,   0,   0,   0,  42,   0,   0,   0, 255,   0,   0,   0, 170, 170, 127,  85,
    145,   0, 109, 109, 218, 109,  72,   0, 145,   0,  72,   0, 218,   0, 109,   0,
    182,   0, 109,   0, 255,   0,  72,   0, 182, 109,  36, 109, 255, 109, 109,   0,
  },
  {  // node_12
    255,   0,   0,   0, 255,   0, 191,   0,   0,   0,   0,   0,  95,   0,  63,   0,
     31,   0,   0,   0, 223,   0, 223,   0,   0,   0,   8,   0, 159,   0, 127,   0,
      0,   0,  85,   0,  56,   0,  28,   0, 255,   0,  28,   0,   0,   0, 226,   0,
      0,   0, 170,   0,  56,   0, 113,   0, 198,   0,   0,   0, 113,   0, 141,   0,
    255,   0,  42,   0, 233,   0,  63,   0, 212,   0,  85,   0, 191,   0, 106,   0,
    191,   0,  21,   0, 170,   0,   8,   0, 170,   0, 127,   0, 148,   0, 148,   0,
  },
  {  // node_13
    255,   0,   0,   0,   0,   0,  63,   0, 191,   0,  95,   0,  31,   0, 223,   0,
    255,   0,  63,   0,  95,   0,  63,   0, 159,   0,   0,   0,   0,   0, 127,   0,
     72,   0,   0,   0,   0,   0,   0,   0, 255,   0,   0,   0,   0,   0,   0,   0,
     72,   0,  72,   0,  36,   0,   8,   0, 218,   0, 182,   0, 145,   0, 109,   0,
    255,   0, 162,   0, 231,   0, 162,   0, 231,   0, 115,   0, 208,   0, 139,   0,
    185,   0,  92,   0, 185,   0,  46,   0, 162,   0,  69,   0, 162,   0,  23,   0,
  },
  {  // node_14
    255,   0,   0,   0,  51,   0,   0,   0,   0,   0,   0,   0, 102,   0,   0,   0,
    204,   0,   0,   0, 153,   0,   0,   0,   0,   0,   0,   0,  51,   0,   0,   0,
      0,   0,   0,   0,   8,   0,  36,   0, 255,   0,   0,   0, 182,   0,   8,   0,
      0,   0,   0,   0,  72,   0, 109,   0, 145,   0,   0,   0, 255,   0, 218,   0,
    212,   0,   8,   0, 170,   0,   0,   0, 127,   0,   0,   0,  85,   0,   8,   0,
    255,   0,   8,   0, 170,   0,   0,   0, 127,   0,   0,   0,  42,   0,   8,   0,
  },
  {  // node_15
    255,   0,   0,   0,   0,   0,   0,   0,  36,   0,   0,   0, 182,   0,   0,   0,
    218,   0,   0,   0,   0,   0,   0,   0,  72,   0,   0,   0, 145,   0, 109,   0,
     36,   0,  36,   0,   0,   0,   0,   0, 255,   0,   0,   0, 182,   0,   0,   0,
      0,   0,   0,   0,   0,   0,   0, 109, 218,   0,   0,   0, 145,   0,  72,  72,
    255,   0,  28,   0, 226,   0,  56,   0, 198,   0,   0,   0,   0,   0,  28,  28,
    170,   0,   0,   0, 141,   0,   0,   0, 113,   0,   0,   0,  85,  85,  85,  85,
  },
  {  // node_16
    255,   0,   0,   0,   0,   0,  95,   0,   0,   0, 127,   0,   0,   0,   0,   0,
    223,   0,  95,   0,  63,   0,  31,   0, 191,   0,   0,   0, 159,   0,   0,   0,
      0,   0,  31,   0, 255,   0,   0,   0,   0,   0,  95,   0, 223,   0,   0,   0,
      0,   0,  63,   0, 191,   0,   0,   0,   0,   0,   0,   0, 159,   0, 127,   0,
    141,   0,  28,   0,  28,   0,  28,   0, 113,   0,   8,   0,   8,   0,   8,   0,
    255,   0,   0,   0, 226,   0,   0,   0, 198,   0,  56,   0, 170,   0,  85,   0,
  },
  {  // node_17
    255,   0,   0,   0,   8,   0,   0,   0, 182,   0,   0,   0,  72,   0,   0,   0,
    218,   0,   0,   0,  36,   0,   0,   0, 145,   0,   0,   0, 109,   0,   0,   0,
      0,   0,  51,  25,  76,  25,  25,   0, 153,   0,   0,   0, 127, 102, 178,   0,
    204,   0,   0,   0,   0,   0, 255,   0,   0,   0, 102,   0, 229,   0,  76,   0,
    113,   0,   0,   0, 141,   0,  85,   0,   0,   0,   0,   0, 170,   0,   0,   0,
     56,  28, 255,   0,   0,   0,   0,   0, 198,   0,   0,   0, 226,   0,   0,   0,
  },
  {  // node_18
    255,   0,   8,   0,  28,   0,  28,   0, 198,   0,  56,   0,  56,   0,  85,   0,
    255,   0,  85,   0, 113,   0, 113,   0, 226,   0, 141,   0, 170,   0, 141,   0,
      0,   0,   0,   0,   0,   0,   0,   0, 255,   0,   0,   0, 127,   0,   0,   0,
      0,   0,   0,   0,   0,   0,   0,   0,  63,   0,   0,   0, 191,   0,   0,   0,
    255,   0,   0,   0, 255,   0, 127,   0,   0,   0,  85,   0,   0,   0, 212,   0,
      0,   0, 212,   0,  42,   0, 170,   0,   0,   0, 127,   0,   0,   0,   0,   0,
  },
  {  // node_19
    255,   0,   0,   0,   0,   0, 218,   0, 182,   0,   0,   0,   0,   0, 145,   0,
    145,   0,  36,   0,   0,   0, 109,   0, 109,   0,   0,   0,  72,   0,  36,   0,
      0,   0,   0,   0, 109,   0,   8,   0,  72,   0,   0,   0, 255,   0, 182,   0,
      0,   0,   0,   0, 145,   0,   8,   0,  36,   0,   8,   0, 218,   0, 182,   0,
    255,   0,   0,   0,   0,   0, 226,   0,  85,   0,   0,   0, 141,   0,   0,   0,
      0,   0,   0,   0, 170,   0,  56,   0, 198,   0,   0,   0, 113,   0,  28,   0,
  },
  {  // node_20
    255,   0,   0,   0, 113,   0,   0,   0, 198,   0,  56,   0,  85,   0,  28,   0,
    255,   0,   0,   0, 226,   0,   0,   0, 170,   0,   0,   0, 141,   0,   0,   0,
      0,   0,   0,   0,   0,   0,   0,   0, 255,   0, 145,   0, 109,   0, 218,   0,
     36,   0, 182,   0,  72,   0,  72,   0, 255,   0,   0,   0,   0,   0, 109,   0,
     36,   0,  36,   0, 145,   0,   0,   0,  72,   0,  72,   0, 182,   0,   0,   0,
     72,   0,  72,   0, 218,   0,   0,   0, 109,   0, 109,   0, 255,   0,   0,   0,
  },
  {  // node_21
    255,   0,   0,   0, 218,   0,   0,   0, 145,   0,   0,   0,  36,   0,   0,   0,
    218,   0,   0,   0,  36,   0,   0,   0, 182,   0,  72,   0,   0,   0, 109,   0,
      0,   0,   0,   0,   8,   0,   0,   0, 255,   0,  85,   0, 212,   0,  42,   0,
      0,   0,   0,   0,   8,   0,   0,   0,  85,   0, 170,   0, 127,   0,  42,   0,
    109,   0, 109,   0, 255,   0,   0,   0,  72,   0,  72,   0, 218,   0,   0,   0,
    145,   0, 182,   0, 255,   0,   0,   0,  36,   0,  36,   0, 218,   0,   8,   0,
  },
  {  // node_22
    255,   0,   0,   0,  42,   0,   0,   0, 212,   0,   0,   0,   8,   0, 212,   0,
    170,   0,   0,   0,  85,   0,   0,   0, 212,   0,   8,   0, 127,   0,   8,   0,
    255,   0,  85,   0,   0,   0,   0,   0, 226,   0,  85,   0,   0,   0, 198,   0,
      0,   0, 141,   0,  56,   0,   0,   0, 170,   0,  28,   0,   0,   0, 113,   0,
    113,   0,  56,   0, 255,   0,   0,   0,  85,   0,  56,   0, 226,   0,   0,   0,
      0,   0, 170,   0,   0,   0, 141,   0,  28,   0,  28,   0, 198,   0,  28,   0,
  },
  {  // node_23
    255,   0,   0,   0, 229,   0,   0,   0, 204,   0, 204,   0,   0,   0,  76,   0,
    178,   0, 153,   0,  51,   0, 178,   0, 178,   0, 127,   0, 102,  51,  51,  25,
      0,   0,   0,   0,   0,   0,   0,  31,   0,   0,   0,   0, 255,   0,   0,  31,
      0,   0,   8,   0,   0,   0, 191, 159, 127,  95,  95,   0, 223,   0,  63,   0,
    255,   0, 255,   0, 204, 204, 204, 204,   0,   0,  51,  51,  51,  51,   0,   0,
    204,   0, 204,   0, 153, 153, 153, 153, 153,   0,   0,   0, 102, 102, 102, 102,
  },
  {  // node_24
    170,   0,   0,   0,   0, 255,   0,   0, 198,   0,   0,   0,   0,  28,   0,   0,
    141,   0,   0,   0,   0, 226,   0,   0,  56,   0,   0, 113,   0,  85,   0,   0,
    255,   0,   0,   0,   0, 113,   0,   0,  85,   0,   0,   0,   0, 226,   0,   0,
    141,   0,   0,   8,   0, 170,  56,  56, 198,   0,   0,  56,   0, 141,  28,   0,
    255,   0,   0,   0,   0, 191,   0,   0, 159,   0,   0,   0,   0, 223,   0,   0,
     95,   0,   0,   0,   0,  63,   0,   0, 127,   0,   0,   0,   0,  31,   0,   0,
  },
};

// drum_map[5][5] of pattern_generator.cc as node numbers: [x >> 6][y >> 6].
const uint8_t gridsDrumMap[5][5] PROGMEM = {
  { 10, 8, 0, 9, 11 },
  { 15, 7, 13, 12, 6 },
  { 18, 14, 4, 5, 3 },
  { 23, 16, 21, 1, 2 },
  { 24, 19, 17, 20, 22 },
};

// avrlib/op.h: U8Mix() and U8U8MulShift8().
static inline uint8_t gridsU8Mix(uint8_t a, uint8_t b, uint8_t balance) {
  return (uint16_t)((uint16_t)a * (uint8_t)(255 - balance) + (uint16_t)b * balance) >> 8;
}
static inline uint8_t gridsU8U8MulShift8(uint8_t a, uint8_t b) {
  return (uint16_t)((uint16_t)a * b) >> 8;
}

static inline const uint8_t *gridsNode(uint8_t i, uint8_t j) {
  return gridsNodes[pgm_read_byte(&gridsDrumMap[i][j])];
}

// PatternGenerator::ReadDrumMap(): the level (0..255) of one part at one step, mixed from the
// four nodes around (x, y).
static uint8_t __attribute__((unused)) gridsReadDrumMap(uint8_t step, uint8_t instrument, uint8_t x, uint8_t y) {
  uint8_t i = x >> 6;
  uint8_t j = y >> 6;
  uint8_t offset = (instrument * GRIDS_STEPS) + step;
  uint8_t a = pgm_read_byte(gridsNode(i, j) + offset);
  uint8_t b = pgm_read_byte(gridsNode(i + 1, j) + offset);
  uint8_t c = pgm_read_byte(gridsNode(i, j + 1) + offset);
  uint8_t d = pgm_read_byte(gridsNode(i + 1, j + 1) + offset);
  return gridsU8Mix(gridsU8Mix(a, b, (uint8_t)(x << 2)), gridsU8Mix(c, d, (uint8_t)(x << 2)), (uint8_t)(y << 2));
}

// The drum outputs of one step as EvaluateDrums() sets them in state_ (output_clock off):
// bit 0..2 = BD, SD, HH hit, bit 3..5 = BD, SD, HH accent. density[] = the three fills,
// perturbation[] = part_perturbation_[]. Only 8-bit math: cheap enough for an interrupt.
static uint8_t gridsDrumHits(uint8_t step, uint8_t x, uint8_t y, const uint8_t *density, const uint8_t *perturbation) {
  uint8_t i = (uint16_t)(x << 2) >> 8;  // x >> 6 (written so -Os makes no shift loop of it)
  uint8_t j = (uint16_t)(y << 2) >> 8;
  const uint8_t *a_map = gridsNode(i, j);
  const uint8_t *b_map = gridsNode(i + 1, j);
  const uint8_t *c_map = gridsNode(i, j + 1);
  const uint8_t *d_map = gridsNode(i + 1, j + 1);
  uint8_t fx = x << 2;
  uint8_t fy = y << 2;
  uint8_t state = 0;
  uint8_t accent_bits = 0;
  uint8_t instrument_mask = 1;
  uint8_t offset = step;  // (instrument * kStepsPerPattern) + step
  for (uint8_t part = 0; part < GRIDS_PARTS; ++part) {
    uint8_t a = pgm_read_byte(a_map + offset);
    uint8_t b = pgm_read_byte(b_map + offset);
    uint8_t c = pgm_read_byte(c_map + offset);
    uint8_t d = pgm_read_byte(d_map + offset);
    uint8_t level = gridsU8Mix(gridsU8Mix(a, b, fx), gridsU8Mix(c, d, fx), fy);
    uint8_t p = perturbation[part];
    if (level < 255 - p) {
      level += p;
    } else {
      // The sequencer from Anushri uses a weird clipping rule here. Comment
      // this line to reproduce its behavior.
      level = 255;
    }
    uint8_t threshold = ~density[part];
    if (level > threshold) {
      if (level > GRIDS_ACCENT_LEVEL) {
        accent_bits |= instrument_mask;
      }
      state |= instrument_mask;
    }
    instrument_mask <<= 1;
    offset += GRIDS_STEPS;
  }
  return state | (accent_bits << 3);
}

// PatternGenerator's state (its static members). Only the clock interrupts change it.
volatile uint8_t gridsStep;                       // step_: the step the next pulse plays
volatile uint8_t gridsPulse;                      // pulse_
volatile uint8_t gridsPerturbation[GRIDS_PARTS];  // part_perturbation_, drawn on step 0
volatile uint16_t gridsRngState = 0x21;           // avrlib Random::rng_state_ (its start value)
// What the pattern is computed from (settings_ and options_.swing). The main loop writes them.
volatile uint8_t gridsX, gridsY;               // map X and Y
volatile uint8_t gridsRandomness;              // CHAOS (randomness; the swing amount with swing on)
volatile uint8_t gridsDensity[GRIDS_PARTS];    // BD, SD, HH fill
volatile bool gridsSwing;                      // options_.swing

// avrlib Random::Update(): Galois LFSR, x^16 + x^14 + x^13 + x^11, period 65535.
static inline void gridsRandomUpdate() {
  uint16_t s = gridsRngState;
  gridsRngState = (s >> 1) ^ (-(s & 1) & 0xb400);
}

// avrlib Random::GetByte().
static inline uint8_t gridsRandomByte() {
  gridsRandomUpdate();
  return (uint8_t)(gridsRngState >> 8);
}

// PatternGenerator::Reset().
static inline void gridsReset() {
  gridsStep = 0;
  gridsPulse = 0;
}

// PatternGenerator::TickClock(num_pulses) in drum mode: Evaluate() for this pulse, then the
// pulse and step counters move num_pulses on (6 / 3 / 1 per clock pulse at 4 / 8 / 24 ppqn).
// Returns the drum outputs of this pulse (as gridsDrumHits()), 0 between two steps.
static uint8_t gridsTick(uint8_t num_pulses) {
  uint8_t state = 0;
  gridsRandomUpdate();  // Evaluate(): the random bit of state_ (Grids' 8th output, not used here)
  uint8_t step = gridsStep;
  uint8_t pulse = gridsPulse;
  if (pulse == 0) {  // Evaluate(): refresh only at step changes
    // EvaluateDrums(): at the beginning of a pattern, decide on perturbation levels.
    if (step == 0) {
      uint8_t randomness = gridsSwing ? 0 : gridsRandomness >> 2;
      for (uint8_t i = 0; i < GRIDS_PARTS; ++i) {
        gridsPerturbation[i] = gridsU8U8MulShift8(gridsRandomByte(), randomness);
      }
    }
    // (Called from the clock interrupts: nothing else changes these arrays meanwhile.)
    state = gridsDrumHits(step, gridsX, gridsY, (const uint8_t *)gridsDensity,
                          (const uint8_t *)gridsPerturbation);
  }
  // TickClock(): wrap into ppqn steps, then into the pattern's steps.
  pulse += num_pulses;
  while (pulse >= GRIDS_PULSES_PER_STEP) {
    pulse -= GRIDS_PULSES_PER_STEP;
    ++step;
  }
  if (step >= GRIDS_STEPS) {
    step -= GRIDS_STEPS;
  }
  gridsStep = step;
  gridsPulse = pulse;
  return state;
}

// PatternGenerator::swing_amount() without its sign (0..42). With swing on, the internal clock
// makes a pulse (128 + amount) / 128 as long on steps 1, 2, 5, 6, ... (step & 2 == 0) and
// (128 - amount) / 128 on the others.
static inline uint8_t gridsSwingAmount() {
  return gridsSwing ? gridsU8U8MulShift8(gridsRandomness, 42 + 1) : 0;
}
