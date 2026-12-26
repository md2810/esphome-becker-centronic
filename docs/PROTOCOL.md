# Becker Centronic radio protocol

Derived from captures of an EC411-III wall transmitter and checked against published packets of other senders. Reference implementation: [`centronic_codec.h`](../centronic_codec.h).

## Physical layer

| | |
|---|---|
| Frequency | 868.283 MHz |
| Modulation | 2-FSK, 25.4 kHz deviation |
| Coding | Manchester, half-bit T = 416.67 µs (1200 bit/s) |
| Bit `1` / `0` | LOW→HIGH / HIGH→LOW (HIGH = upper frequency) |

One key press is a single burst:

| Part | Content |
|---|---|
| Clock | about 12 × (HIGH T, LOW T) |
| Sync | 2 × (HIGH 4T, LOW 4T) |
| Press frame | 2–3 times |
| Release frame | 2 times |

Each frame is HIGH 4T, 65 Manchester bits, LOW 4T (57.5 ms). A burst with 3 + 2 frames takes about 304 ms. The number of clock cycles is inferred from the burst length; 8 were directly visible.

## Frame content

Start bit `1`, then 16 nibbles, most significant bit first. Plain nibbles `r[0..15]`:

| Nibble | Meaning |
|---|---|
| 0–3 | `S = (0xFFFF + 0x708F * counter) mod 2^16` |
| 4, 5 | Remote type / channel. `0, 0` for the single-channel wall transmitter, `1, 1` for the USB stick on channel 1; their order is not known |
| 6 | Command |
| 7 | Command modifier |
| 8 | Parity, see below |
| 9 | always `1` |
| 10–14 | Unit ID of the sender (20 bit) |
| 15 | always `0` |

Nibble 8 holds four parity bits (1 = odd number of ones), from most to least significant: nibbles 0–3, 4–7, 9–11, 12–15.

### Commands

| Nibble 6 | Command |
|---|---|
| 0 | Release |
| 1 | Stop |
| 2 | Up |
| 4 | Down |
| 8 | Pair |
| 9 | Clear position (from centronic-py, not observed) |

| Nibble 7 | Modifier |
|---|---|
| 0 | Normal press |
| 1, 2, 3 | Held for 3, 6, 9 s (from centronic-py; 1 confirmed on air) |
| 4 | Double press |

## Encoding

```
OFFSET = 1 2 3 4 11 10 9 8 7 6 5 4 3 2 1 0
SBOX   = 9 4 B C 5 F 3 6 A 8 1 0 E 2 D 7

n[i] = (r[i] + OFFSET[i]) mod 16
n[i] = n[i] XOR r[i mod 4]        for i = 4..15
sent = SBOX[n[i]]
```

There is no key: anyone receiving a packet can read the unit ID and counter.

## Counter

Every distinct frame uses the next counter value, so a normal press consumes two (press and release). Repeated frames are identical.

Receiver behaviour, as documented by [centronic-py](https://github.com/ole1986/centronic-py/blob/master/TECHNICAL.md) for the USB stick:

- A frame is accepted if its counter is 1 to 49 ahead of the last one.
- The same command three times in a row makes the receiver adopt a new counter.
- Pairing adopts the counter of the new sender.

## Pairing an additional sender

1. Hold the pair key of the master transmitter for 3 s.
2. The new sender transmits `pair/1`, `release`, `pair/1`, `release` with consecutive counters.

Tested with a Roto roof window shutter. Do not send `pair/3` (held for 9 s) in this context: a 10 s press overwrites or deletes senders.

## Test vectors

| Packet (65 bits, left-aligned hex) | Content | Source |
|---|---|---|
| `CA5E62DB2542C1DB8` | counter 0, unit `1737C`, down | [FHEM forum](https://forum.fhem.de/index.php/topic,110043.0.html) |
| `CA5E62AB5D0716BB8` | counter 0, unit `FFFFF`, up | [centronic-py](https://github.com/ole1986/centronic-py/blob/master/TECHNICAL.md) |

74 further packets from the EC411-III decode and re-encode without a single bit error. They are not published because they contain the ID of a transmitter in use.
