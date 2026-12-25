// stb_image.h の本体（-lstb_image）。使うほうは #include <stb_image.h> だけでよい（2026-12-25）
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_SIMD                // slimcc には arm_neon.h がない
#include "stb_image.h"
