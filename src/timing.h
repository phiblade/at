#ifndef AT_TIMING_H
#define AT_TIMING_H

#if defined(AT_PHASE_TIMINGS) && AT_PHASE_TIMINGS
#include <stdio.h>
#include <time.h>

static inline struct timespec at_timing_start(void)
{
    struct timespec now = {0};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now;
}

static inline void at_timing_end(const char *phase, struct timespec *start)
{
    struct timespec end;
    if (clock_gettime(CLOCK_MONOTONIC, &end) == 0) {
        double ms = (end.tv_sec - start->tv_sec) * 1000.0 +
                    (end.tv_nsec - start->tv_nsec) / 1000000.0;
        fprintf(stderr, "at timing  %9.3f ms  %s\n", ms, phase);
        *start = end;
    }
}

#define AT_TIMER(name) struct timespec name = at_timing_start()
#define AT_PHASE(name, label) at_timing_end(label, &(name))
#else
#define AT_TIMER(name) ((void)0)
#define AT_PHASE(name, label) ((void)0)
#endif
#endif
