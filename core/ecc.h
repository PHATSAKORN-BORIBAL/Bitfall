// SEC-DED error-correcting code for 32-bit words: Hamming(38,32) plus an overall
// parity bit. Corrects any single flipped bit out of 39, detects any two.
//
// Codeword positions are numbered 1..38; powers of two hold check bits and the
// remaining 32 positions hold data. The code is linear, so the check bits of a
// word are the XOR of the check bits of its four bytes: four table lookups.
#pragma once
#include "isa.h"

namespace bf {

struct EccTables {
  u8 pos[32];         // data bit -> codeword position
  u8 enc[4][256];     // byte lane, value -> 7 check bits
  u8 data_bit[64];    // codeword position -> data bit index + 1, or 0
};

constexpr u32 parity32(u32 v) {
  v ^= v >> 16; v ^= v >> 8; v ^= v >> 4;
  return (0x6996u >> (v & 15)) & 1;
}

constexpr EccTables make_ecc_tables() {
  EccTables t{};
  int n = 0;
  for (u32 p = 1; p <= 38; p++)
    if (p & (p - 1)) { t.pos[n] = (u8)p; t.data_bit[p] = (u8)(n + 1); n++; }
  for (int lane = 0; lane < 4; lane++)
    for (int v = 0; v < 256; v++) {
      u32 syn = 0;
      for (int b = 0; b < 8; b++)
        if ((v >> b) & 1) syn ^= t.pos[lane * 8 + b];
      // Bit 6 is the overall parity over data and the six Hamming check bits.
      t.enc[lane][v] = (u8)(syn | ((parity32((u32)v) ^ parity32(syn)) << 6));
    }
  return t;
}

inline constexpr EccTables ECC = make_ecc_tables();

constexpr u8 ecc_encode(u32 w) {
  return ECC.enc[0][w & 255] ^ ECC.enc[1][(w >> 8) & 255] ^ ECC.enc[2][(w >> 16) & 255] ^ ECC.enc[3][w >> 24];
}

enum class EccStatus : u32 { Clean, Corrected, Uncorrectable };

// Repairs `word`/`check` in place when a single bit is wrong.
constexpr EccStatus ecc_check(u32& word, u8& check) {
  const u8 want = ecc_encode(word);
  if (want == (check & 0x7f)) return EccStatus::Clean;
  const u32 syn = (want ^ check) & 0x3f;
  const u32 odd = parity32(word) ^ parity32(check & 0x7f);  // whole codeword has even parity
  if (!odd) return EccStatus::Uncorrectable;
  if (syn == 0 || (syn & (syn - 1)) == 0) {  // a check bit itself flipped
    check = want;
    return EccStatus::Corrected;
  }
  if (syn > 38) return EccStatus::Uncorrectable;
  word ^= 1u << (ECC.data_bit[syn] - 1);
  check = ecc_encode(word);
  return EccStatus::Corrected;
}

}  // namespace bf
