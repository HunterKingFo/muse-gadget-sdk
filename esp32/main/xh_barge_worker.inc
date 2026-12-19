/* Included by voice.c. The wake model is owned by this worker only between
 * xh_kw_begin() and xh_kw_end(); standby retains the original voice-task owner.
 * Clean PCM stays in a bounded, volatile queue; only a detected epoch leaves it.
 */
#define XH_KW_JOB_SAMPLES 512
#define XH_KW_MAX_AGE_US 250000
typedef struct {
    unsigned epoch; /* 0 is a teardown barrier */
    unsigned n;
    int64_t ready_at;
    bool profile;
    int16_t pcm[XH_KW_JOB_SAMPLES];
} xh_kw_job_t;

static QueueHandle_t s_kw_jobs;
static TaskHandle_t s_kw_owner;
static atomic_uint s_kw_epoch = 1, s_kw_hit, s_kw_drop;
static atomic_uint s_kw_scores, s_kw_max, s_kw_us, s_kw_runs;
static xh_kw_job_t s_kw_submit;

static void xh_kw_score(void *ctx, float probability) {
    (void)ctx;
    const unsigned score = (unsigned)(probability * 1000.0f + 0.5f);
    atomic_fetch_add(&s_kw_scores, 1);
    unsigned old = atomic_load(&s_kw_max);
    while (old < score && !atomic_compare_exchange_weak(&s_kw_max, &old, score)) {}
}

static void xh_kw_worker(void *arg) {
    (void)arg;
    unsigned epoch = 0;
    bool profile = false;
    xh_kw_job_t job;
    for (;;) {
        if (xQueueReceive(s_kw_jobs, &job, portMAX_DELAY) != pdTRUE) continue;
        if (!job.epoch) {
            if (profile) wake_word_score_observer(NULL, NULL);
            profile = false;
            epoch = 0;
            wake_word_reset();
            TaskHandle_t owner = s_kw_owner;
            memset(&job, 0, sizeof(job));
            xTaskNotifyGive(owner);
            continue;
        }
        if (job.epoch != atomic_load(&s_kw_epoch) ||
            esp_timer_get_time() - job.ready_at > XH_KW_MAX_AGE_US ||
            !wake_word_turn_wanted()) {
            epoch = 0;
            if (job.profile) atomic_fetch_add(&s_kw_drop, 1);
            continue;
        }
        if (job.epoch != epoch) {
            epoch = job.epoch;
            wake_word_reset();
        }
        if (job.profile != profile) {
            profile = job.profile;
            wake_word_score_observer(profile ? xh_kw_score : NULL, NULL);
        }
        int64_t begin = profile ? esp_timer_get_time() : 0;
        if (wake_word_feed(job.pcm, job.n) && epoch == atomic_load(&s_kw_epoch))
            atomic_store(&s_kw_hit, epoch);
        if (profile) {
            atomic_fetch_add(&s_kw_us, (unsigned)(esp_timer_get_time() - begin));
            atomic_fetch_add(&s_kw_runs, 1);
        }
    }
}

static bool xh_kw_begin(void) {
    if (!s_kw_jobs) {
        s_kw_jobs = xQueueCreateWithCaps(5, sizeof(xh_kw_job_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        // AEC/capture is pinned to core 1 on this build. This worker yields
        // to Wi-Fi/system work on core 0, not to the capture/DMA loop.
        if (!s_kw_jobs || xTaskCreatePinnedToCoreWithCaps(xh_kw_worker, "xh_kw", 8192,
                NULL, 4, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
            if (s_kw_jobs) vQueueDeleteWithCaps(s_kw_jobs);
            s_kw_jobs = NULL;
            ESP_LOGW(TAG, "no keyword worker; volume keys still work");
            return false;
        }
    }
    s_kw_owner = xTaskGetCurrentTaskHandle();
    atomic_store(&s_kw_hit, 0);
    return true;
}

static void xh_kw_invalidate(void) {
    unsigned next = atomic_fetch_add(&s_kw_epoch, 1) + 1;
    if (!next) atomic_store(&s_kw_epoch, 1);
    atomic_store(&s_kw_hit, 0);
}

static void xh_kw_feed(const int16_t *pcm, size_t n, bool profile) {
    if (!n || n > XH_KW_JOB_SAMPLES) return;
    s_kw_submit.epoch = atomic_load(&s_kw_epoch);
    s_kw_submit.n = n;
    s_kw_submit.ready_at = esp_timer_get_time();
    s_kw_submit.profile = profile;
    memcpy(s_kw_submit.pcm, pcm, n * sizeof(*pcm));
    if (xQueueSend(s_kw_jobs, &s_kw_submit, 0) != pdTRUE) {
        if (profile) atomic_fetch_add(&s_kw_drop, 1);
        // A gap must not splice separate syllables into one recognition.
        xh_kw_invalidate();
    }
}

static bool xh_kw_take(void) {
    const unsigned hit = atomic_exchange(&s_kw_hit, 0);
    return hit && hit == atomic_load(&s_kw_epoch);
}

static void xh_kw_end(void) {
    xh_kw_invalidate();
    memset(&s_kw_submit, 0, sizeof(s_kw_submit));
    xQueueSend(s_kw_jobs, &s_kw_submit, portMAX_DELAY);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}
