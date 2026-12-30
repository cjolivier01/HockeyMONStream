// Made by scripts/shift_reader_fixtures.py: do not edit. Numbers drawn in a 5 x 7 block font and what the released
// reader reads in them, for a test that is given the model file.
// SHIFT_READER_SMOKE(text, dot, margin, fr, fg, fb, br, bg, bb, width, height, picture hash,
//                    resized hash, read, confidence)
//   Each font dot is a dot x dot square, digits one dot column apart, margin pixels around;
//   hashes are FNV-1a 64 over the RGB bytes of the drawn picture and of its 128 x 32 resize.
//   The confidence is what ONNX Runtime 1.30.0 gave on 4 threads; other thread counts move it
//   in the sixth decimal.
SHIFT_READER_SMOKE("17", 6, 9, 240, 240, 240, 20, 40, 120, 84, 60, 0x42f6fd95a3e2fdd5u, 0xc036b112a9770ddau, "17", 0.996362f)
SHIFT_READER_SMOKE("8", 6, 9, 240, 240, 240, 20, 40, 120, 48, 60, 0x8526b7655963d215u, 0xd928e21e0ccd7e79u, "8", 0.774802f)
SHIFT_READER_SMOKE("42", 5, 7, 30, 30, 30, 230, 200, 40, 69, 49, 0x701c34b17188fe81u, 0xedbb7bcd11bf1317u, "42", 0.997922f)
SHIFT_READER_SMOKE("96", 7, 10, 250, 250, 250, 180, 20, 30, 97, 69, 0xb04b7bc0923edd41u, 0x2d5505f3d9649cdfu, "96", 0.993136f)
SHIFT_READER_SMOKE("05", 6, 9, 20, 20, 20, 235, 235, 235, 84, 60, 0x19b8c9774cde2805u, 0xe8854c6155049334u, "05", 0.922057f)
SHIFT_READER_SMOKE("3", 9, 12, 255, 220, 0, 10, 10, 10, 69, 87, 0x2e08e659976401e9u, 0x7283bae7561a8c68u, "3", 0.978578f)
SHIFT_READER_SMOKE("70", 4, 6, 240, 240, 240, 0, 90, 50, 56, 40, 0x0a7242e21ef99c25u, 0x5be560a0a337f862u, "70", 0.922323f)
SHIFT_READER_SMOKE("21", 12, 16, 10, 10, 60, 200, 200, 210, 164, 116, 0x65c67c1dc45e2925u, 0x6b8d410f24801cacu, "21", 0.980805f)
