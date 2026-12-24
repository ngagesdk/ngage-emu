/* ngage-emu: logging. The core reports through a host-supplied sink. */
#ifndef NG_LOG_H
#define NG_LOG_H

typedef enum
{
    NG_LOG_ERROR = 0,
    NG_LOG_WARN = 1,  /* guest did something UNPREDICTABLE or unmodelled */
    NG_LOG_INFO = 2,  /* what the machine does: start-up, devices starting and stopping */
    NG_LOG_DEBUG = 3, /* each message and setting between the chips (run --verbose) */
    NG_LOG_TRACE = 4  /* each instruction (run --trace) */
} NgLogLevel;

typedef void (*NgLogSink)(NgLogLevel level, const char *msg);

void ng_log_set_sink(NgLogSink sink);
void ng_log_set_level(NgLogLevel level);
int ng_log_enabled(NgLogLevel level);

/* A function that takes a printf format as argument fmt and what goes in it
 * from argument args on, for the compiler to check its callers. */
#if defined(__MINGW32__) && !defined(__clang__)
#define NG_PRINTF(fmt, args) __attribute__((format(gnu_printf, fmt, args)))
#elif defined(__GNUC__) || defined(__clang__)
#define NG_PRINTF(fmt, args) __attribute__((format(printf, fmt, args)))
#else
#define NG_PRINTF(fmt, args)
#endif

NG_PRINTF(2, 3)
void ng_log(NgLogLevel level, const char *fmt, ...);

#endif
