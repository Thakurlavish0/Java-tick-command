#pragma once

#include <android/log.h>

namespace tickcommand {
void log(int, const char*, ...) __attribute__((format(printf, 2, 3)));
}
