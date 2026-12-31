# Migration scheduler overhead

The corrected four-client study reported an adaptive-minus-default response p99 increase of 27.75 ms and migration duration increase of 29.03 ms. That comparison combined sampling, decision work, and worker pauses. It could not isolate their individual effects. The previous campaign also found that MinGW effectively rounded its original sub-millisecond sleep implementation to zero. The follow-up retains the corrected waitable timer. [Prior study](LATENCY_AWARE_MIGRATION_RESULTS.md)

The worker samples on existing cooperative checkpoints. Every 32 callbacks it reads backlog and sequence lag under the admission gate, copies recent foreground service samples under their own mutex, and computes a percentile when the sample count is sufficient. The pauses run after those locks are released. Backend operations with no cooperative checkpoint remain noninterruptible. Foreground wait instrumentation is held constant across the measurement-only and both pacing arms. The original arm omits the additional scheduler and index-wait measurements.

The measurement-only arm follows the adaptive observation and decision path without requesting a sleep. The fixed-budget arm keeps equivalent measurements and requests a pause after every 256 safe callbacks. Both pacing arms suppress pauses when the deadline is close, sequence lag is high, or migration is stopping. A callback represents a safe location in code and its amount of work varies by stage and backend.

The existing adaptive policy remains opt-in. The 20 µs service target was carried over from the separate corrected confirmation campaign. The follow-up pairs traces and measures foreground tails, completed migrations, and migration duration.
