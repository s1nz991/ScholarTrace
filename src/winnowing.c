#include "st_winnowing.h"

#include <stdlib.h>

/* Custom circular-buffer monotonic deque of size_t indices (O(1) push/pop at both ends). */
typedef struct {
    size_t *buf;
    size_t capacity;
    size_t head;
    size_t size;
} StIndexDeque;

static int deque_init(StIndexDeque *dq, size_t capacity) {
    dq->buf = (size_t *)malloc(capacity * sizeof(size_t));
    if (!dq->buf) return -1;
    dq->capacity = capacity;
    dq->head = 0;
    dq->size = 0;
    return 0;
}

static void deque_free(StIndexDeque *dq) {
    free(dq->buf);
    dq->buf = NULL;
    dq->capacity = 0;
    dq->head = 0;
    dq->size = 0;
}

static inline bool deque_empty(const StIndexDeque *dq) {
    return dq->size == 0;
}

static inline size_t deque_front(const StIndexDeque *dq) {
    return dq->buf[dq->head];
}

static inline size_t deque_back(const StIndexDeque *dq) {
    return dq->buf[(dq->head + dq->size - 1) % dq->capacity];
}

static inline void deque_pop_front(StIndexDeque *dq) {
    dq->head = (dq->head + 1) % dq->capacity;
    dq->size--;
}

static inline void deque_pop_back(StIndexDeque *dq) {
    dq->size--;
}

static inline void deque_push_back(StIndexDeque *dq, size_t val) {
    size_t tail = (dq->head + dq->size) % dq->capacity;
    dq->buf[tail] = val;
    dq->size++;
}

int st_winnow_with_trace(
    const StKGramHash *kgrams,
    size_t kgram_count,
    size_t window_size,
    StFingerprint **out_fps,
    size_t *out_fp_count,
    StWinnowStep **out_steps,
    size_t *out_step_count
) {
    if (!out_fps || !out_fp_count || window_size == 0) return -1;
    *out_fps = NULL;
    *out_fp_count = 0;
    if (out_steps) *out_steps = NULL;
    if (out_step_count) *out_step_count = 0;

    if (!kgrams || kgram_count == 0) return 0;

    StFingerprint *fps = (StFingerprint *)malloc(kgram_count * sizeof(StFingerprint));
    if (!fps) return -1;

    StWinnowStep *steps = NULL;
    if (out_steps && out_step_count) {
        steps = (StWinnowStep *)malloc(kgram_count * sizeof(StWinnowStep));
        if (!steps) {
            free(fps);
            return -1;
        }
    }

    StIndexDeque dq;
    if (deque_init(&dq, window_size + 2) != 0) {
        free(fps);
        free(steps);
        return -1;
    }

    size_t fp_count = 0;
    size_t step_count = 0;
    bool has_last_pos = false;
    size_t last_selected_pos = 0;

    /* Process maximal contiguous runs where k-gram positions increment by 1 */
    size_t run_start = 0;
    while (run_start < kgram_count) {
        size_t run_end = run_start + 1;
        while (run_end < kgram_count &&
               kgrams[run_end].position == kgrams[run_end - 1].position + 1) {
            run_end++;
        }

        size_t m = run_end - run_start;
        if (m < window_size) {
            /* Short run (< w k-grams): emit single rightmost minimum */
            size_t best_idx = run_start;
            for (size_t idx = run_start + 1; idx < run_end; idx++) {
                if (kgrams[idx].hash_value <= kgrams[best_idx].hash_value) {
                    best_idx = idx;
                }
            }
            const StKGramHash *chosen = &kgrams[best_idx];
            bool newly_emitted = (!has_last_pos || chosen->position != last_selected_pos);
            if (newly_emitted) {
                fps[fp_count].hash_value = chosen->hash_value;
                fps[fp_count].position = chosen->position;
                fp_count++;
                last_selected_pos = chosen->position;
                has_last_pos = true;
            }
            if (steps) {
                steps[step_count].window_index = step_count;
                steps[step_count].start_kgram_pos = kgrams[run_start].position;
                steps[step_count].end_kgram_pos = kgrams[run_end - 1].position;
                steps[step_count].selected_position = chosen->position;
                steps[step_count].selected_hash = chosen->hash_value;
                steps[step_count].newly_emitted = newly_emitted;
                step_count++;
            }
        } else {
            dq.head = 0;
            dq.size = 0;
            for (size_t local_i = 0; local_i < m; local_i++) {
                size_t abs_i = run_start + local_i;
                uint64_t cur_hash = kgrams[abs_i].hash_value;

                /* Pop elements >= cur_hash so equal minimums select the RIGHTMOST index */
                while (!deque_empty(&dq) && kgrams[deque_back(&dq)].hash_value >= cur_hash) {
                    deque_pop_back(&dq);
                }
                deque_push_back(&dq, abs_i);

                if (local_i >= window_size - 1) {
                    size_t win_left_abs = abs_i - (window_size - 1);
                    while (!deque_empty(&dq) && deque_front(&dq) < win_left_abs) {
                        deque_pop_front(&dq);
                    }

                    const StKGramHash *chosen = &kgrams[deque_front(&dq)];
                    bool newly_emitted = (!has_last_pos || chosen->position != last_selected_pos);
                    if (newly_emitted) {
                        fps[fp_count].hash_value = chosen->hash_value;
                        fps[fp_count].position = chosen->position;
                        fp_count++;
                        last_selected_pos = chosen->position;
                        has_last_pos = true;
                    }
                    if (steps) {
                        steps[step_count].window_index = step_count;
                        steps[step_count].start_kgram_pos = kgrams[win_left_abs].position;
                        steps[step_count].end_kgram_pos = kgrams[abs_i].position;
                        steps[step_count].selected_position = chosen->position;
                        steps[step_count].selected_hash = chosen->hash_value;
                        steps[step_count].newly_emitted = newly_emitted;
                        step_count++;
                    }
                }
            }
        }
        run_start = run_end;
    }

    deque_free(&dq);
    *out_fps = fps;
    *out_fp_count = fp_count;
    if (out_steps && out_step_count) {
        *out_steps = steps;
        *out_step_count = step_count;
    }
    return 0;
}

int st_winnow(
    const StKGramHash *kgrams,
    size_t kgram_count,
    size_t window_size,
    StFingerprint **out_fps,
    size_t *out_fp_count
) {
    return st_winnow_with_trace(kgrams, kgram_count, window_size, out_fps, out_fp_count, NULL, NULL);
}
