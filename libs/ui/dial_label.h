// The two bytes after "sb.dial:" encode rotation and relative font size.
// The remaining bytes are the UTF-8 label.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    double radians;
    double relative_size;
} SbDialLabel;

static inline bool sb_dial_label(const uint8_t *bytes, size_t len, SbDialLabel *label) {
    if (!bytes || len <= 10 || memcmp(bytes, "sb.dial:", 8) != 0
        || bytes[8] < 33 || bytes[8] > 123 || bytes[9] <= 33 || bytes[9] > 123) return false;
    label->radians = ((int)bytes[8] - 78) * (3.141592653589793 / 90.0);
    label->relative_size = (bytes[9] - 33) * 0.01;
    return true;
}
