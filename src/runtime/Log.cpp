#include "Log.hpp"
#include <cstdarg>

namespace tickcommand {
void log(int priority, const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    __android_log_vprint(priority, "TickCommand", format, arguments);
    va_end(arguments);
}
}
