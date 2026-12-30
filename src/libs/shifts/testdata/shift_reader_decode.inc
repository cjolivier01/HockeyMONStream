// Made by scripts/shift_reader_fixtures.py: do not edit. Made-up answers of the recogniser and what the decode makes
// of them.
// SHIFT_READER_DECODE_CASE(name, fill, entries, text, confidence bits, logit 0 bits, logit 1 bits)
//   The 3 x 95 logits are `fill` everywhere but at the entries, each "position:token=value".
//   text is the expected digit string, "" for no read. The confidence and the two kept logits are
//   float32 bit patterns. Every confidence lies at least 10,000 double rounding steps away from
//   where it would round to another float32, so it does not depend on exp() or on summing order.
// a digit, then the end: one digit; position 2 is not looked at
SHIFT_READER_DECODE_CASE("one_digit", -1000.0f, "0:8=9.5 0:2=3.25 1:0=7.0 1:8=1.5 2:0=4.0", "7", 0x3f7e7781u, 0x41180000u, 0x40e00000u)  // 0.994010985
// digit, digit, end: two digits, three probabilities
SHIFT_READER_DECODE_CASE("two_digits", -1000.0f, "0:2=8.0 0:8=2.0 1:8=6.5 1:0=1.0 2:0=5.0 2:3=0.5", "17", 0x3f7b8889u, 0x41000000u, 0x40d00000u)  // 0.982552111
// the digit 0 first is kept: 07
SHIFT_READER_DECODE_CASE("leading_zero", -1000.0f, "0:1=6.0 0:9=1.0 1:8=6.0 1:0=2.0 2:0=6.0 2:1=3.0", "07", 0x3f6ddec0u, 0x40c00000u, 0x40c00000u)  // 0.929180145
// 00
SHIFT_READER_DECODE_CASE("double_zero", -1000.0f, "0:1=5.0 1:1=5.0 2:0=5.0", "00", 0x3f800000u, 0x40a00000u, 0x40a00000u)  // 1
// 0
SHIFT_READER_DECODE_CASE("zero_alone", -1000.0f, "0:1=4.0 0:11=1.0 1:0=3.0 1:1=1.0", "0", 0x3f56ca4fu, 0x40800000u, 0x40400000u)  // 0.839024484
// the end token first: no text
SHIFT_READER_DECODE_CASE("end_first", -1000.0f, "0:0=5.0 0:2=4.0 1:2=9.0 2:0=9.0", "", 0x00000000u, 0x40a00000u, 0x41100000u)  // 0
// a letter first: no text, whatever follows
SHIFT_READER_DECODE_CASE("letter_first", -1000.0f, "0:11=5.0 0:2=4.5 1:0=9.0", "", 0x00000000u, 0x40a00000u, 0x41100000u)  // 0
// a capital first: no text
SHIFT_READER_DECODE_CASE("capital_first", -1000.0f, "0:37=5.0 0:2=4.5 1:2=9.0 2:0=9.0", "", 0x00000000u, 0x40a00000u, 0x41100000u)  // 0
// a digit and then a letter: no text
SHIFT_READER_DECODE_CASE("digit_then_letter", -1000.0f, "0:2=7.0 1:12=5.0 1:0=4.0 2:0=9.0", "", 0x00000000u, 0x40e00000u, 0x40a00000u)  // 0
// a digit and then a punctuation mark: no text
SHIFT_READER_DECODE_CASE("digit_then_punctuation", -1000.0f, "0:2=7.0 1:76=5.0 1:3=4.0 2:0=9.0", "", 0x00000000u, 0x40e00000u, 0x40a00000u)  // 0
// three digits: no end within three positions, no text
SHIFT_READER_DECODE_CASE("three_digits", -1000.0f, "0:2=7.0 1:3=7.0 2:4=7.0 2:0=6.0", "", 0x00000000u, 0x40e00000u, 0x40e00000u)  // 0
// two digits and a letter: no text
SHIFT_READER_DECODE_CASE("two_digits_then_letter", -1000.0f, "0:2=7.0 1:3=7.0 2:30=7.0 2:0=6.5", "", 0x00000000u, 0x40e00000u, 0x40e00000u)  // 0
// after digit and end, position 2 may hold anything: one digit, two probabilities
SHIFT_READER_DECODE_CASE("one_digit_position_2_ignored", -1000.0f, "0:10=3.0 1:0=2.0 2:5=50.0", "9", 0x3f800000u, 0x40400000u, 0x40000000u)  // 1
// equal logits: the lower token wins, here the digit; its probability is exactly 1/2
SHIFT_READER_DECODE_CASE("tie_digit_letter", -1000.0f, "0:3=2.0 0:40=2.0 1:0=0.0", "2", 0x3f000000u, 0x40000000u, 0x00000000u)  // 0.5
// equal logits of the end token and a digit at position 0: the end token is lower, no text
SHIFT_READER_DECODE_CASE("tie_end_digit_first", -1000.0f, "0:0=2.0 0:5=2.0 1:0=0.0", "", 0x00000000u, 0x40000000u, 0x00000000u)  // 0
// three equal logits at position 1, the end token among them: one digit, probability exactly 1/3 there
SHIFT_READER_DECODE_CASE("tie_end_digit_second", -1000.0f, "0:6=1.0 1:0=-3.0 1:5=-3.0 1:94=-3.0", "5", 0x3eaaaaabu, 0x3f800000u, 0xc0400000u)  // 0.333333343
// all 285 logits equal: token 0 everywhere, the end first, no text
SHIFT_READER_DECODE_CASE("uniform_everywhere", 0.0f, "", "", 0x00000000u, 0x00000000u, 0x00000000u)  // 0
// position 0 leans to a digit, positions 1 and 2 are flat: one digit; 1/95 at position 1
SHIFT_READER_DECODE_CASE("uniform_after_digit", 0.25f, "0:7=0.5", "6", 0x3914bd9fu, 0x3f000000u, 0x3e800000u)  // 0.000141850192
// logits near the largest float32: the largest is subtracted first, nothing overflows
SHIFT_READER_DECODE_CASE("large_logits", -1000.0f, "0:9=3e+38 0:2=2.9e+38 1:0=3e+38 1:9=-3e+38", "8", 0x3f800000u, 0x7f61b1e6u, 0x7f61b1e6u)  // 1
// every logit negative: only differences count
SHIFT_READER_DECODE_CASE("all_negative", -40.0f, "0:4=-30.0 1:6=-31.0 2:0=-32.0", "35", 0x3f744927u, 0xc1f00000u, 0xc1f80000u)  // 0.954241216
// an unsure one-digit read: 0.6756, above the read floor of 0.65 a solver may use
SHIFT_READER_DECODE_CASE("close_call_above", -1000.0f, "0:2=1.0 0:30=0.0 1:0=2.0 1:2=-0.5", "1", 0x3f2cf43du, 0x3f800000u, 0x40000000u)  // 0.67560178
// the same with a little less: 0.6439, below that floor; the decode itself has no floor
SHIFT_READER_DECODE_CASE("close_call_below", -1000.0f, "0:2=1.0 0:30=0.0 1:0=2.0 1:2=0.0", "1", 0x3f24d791u, 0x3f800000u, 0x40000000u)  // 0.643914282
// every token holds a little probability: two digits
SHIFT_READER_DECODE_CASE("spread_two_digits", -6.0f, "0:2=6.0 0:8=3.0 1:3=5.5 1:9=2.0 2:0=7.0 2:2=1.0", "12", 0x3f6bbb6cu, 0x40c00000u, 0x40b00000u)  // 0.920828581
// a logit that is not finite: no read, both kept logits NaN
SHIFT_READER_DECODE_CASE("not_a_number", -1000.0f, "0:2=7.0 1:0=nan 2:0=1.0", "", 0x00000000u, 0x7fc00000u, 0x7fc00000u)  // 0
