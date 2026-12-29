#pragma once

// Host stand-in for lib/Logging/Logging.h: LOG_ERR is a no-op here.
#define LOG_ERR(origin, format, ...) ((void)(origin), (void)(format))
