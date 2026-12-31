// Where the game's big letters sit on the disc. Made by scripts, positions only.
#pragma once
struct Letter { char ch; unsigned at; unsigned char w, h; };
static constexpr const char *kLetterFile = "RAY/LET2.IMG";   // 16 colours, two pixels a byte, left one in the low half
static constexpr unsigned kLetterStride = 512;
static constexpr unsigned kLetterSide = 0x3000;               // the colours of the side of a letter, which is not traced
static constexpr Letter kLetters[] = {
    {'?', 4, 32, 39}, {'!', 164, 16, 39}, {'.', 180, 16, 39}, {'A', 20004, 32, 38}, {'B', 20100, 32, 38}, {'C', 212, 32, 38},
    {'D', 388, 32, 38}, {'E', 20420, 32, 38}, {'F', 36, 32, 39}, {'G', 260, 32, 38}, {'H', 292, 32, 38}, {'I', 484, 16, 38},
    {'J', 324, 32, 38}, {'K', 356, 32, 38}, {'L', 68, 32, 39}, {'M', 420, 32, 38}, {'N', 452, 32, 38}, {'O', 19972, 32, 38},
    {'P', 100, 32, 39}, {'Q', 39588, 32, 37}, {'R', 20036, 32, 38}, {'S', 20068, 32, 38}, {'T', 132, 32, 39}, {'U', 20132, 32, 38},
    {'V', 20164, 32, 38}, {'W', 39748, 32, 37}, {'X', 20228, 32, 38}, {'Y', 20260, 32, 38}, {'Z', 39684, 32, 37}, {'0', 39716, 32, 37},
    {'1', 20292, 32, 38}, {'2', 39780, 32, 37}, {'3', 39620, 32, 37}, {'4', 39492, 32, 37}, {'5', 39524, 32, 37}, {'6', 39556, 32, 37},
    {'7', 20324, 32, 38}, {'8', 20356, 32, 38}, {'9', 20388, 32, 38}, {':', 196, 16, 39},
};
