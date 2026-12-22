/* Fixed capacity. Never trust forwarded IP headers. Each token costs 1000 units. */
typedef struct {
    unsigned long long last, credit;
    unsigned ip;
    int used;
} Bucket;
static Bucket buckets[1024];
#ifndef _WIN32
static pthread_mutex_t bucket_lock = PTHREAD_MUTEX_INITIALIZER;
#endif

static int take_token(unsigned ip) {
    unsigned long long now = clock_ms(), cap = (unsigned long long)burst * 1000;
    unsigned start = (ip * 2654435761u) >> 22;
    Bucket *available_bucket = NULL;
    for (unsigned i = 0; i < 1024; i++) {
        Bucket *b = &buckets[(start + i) & 1023];
        if (!b->used) {
            if (!available_bucket)
                available_bucket = b;
            break;
        }
        unsigned long long elapsed = now - b->last;
        if (b->ip != ip) {
            if (!available_bucket && elapsed >= (cap + rate - 1) / rate)
                available_bucket = b;
            continue;
        }
        b->last = now;
        if (elapsed >= (cap + rate - 1) / rate)
            b->credit = cap;
        else {
            b->credit += elapsed * rate;
            if (b->credit > cap)
                b->credit = cap;
        }
        if (b->credit < 1000)
            return 0;
        b->credit -= 1000;
        return 1;
    }
    if (!available_bucket)
        return 0;
    *available_bucket = (Bucket){now, cap - 1000, ip, 1};
    return 1;
}
static int allowed(unsigned ip) {
    if (!rate)
        return 1;
#ifndef _WIN32
    pthread_mutex_lock(&bucket_lock);
#endif
    int ok = take_token(ip);
#ifndef _WIN32
    pthread_mutex_unlock(&bucket_lock);
#endif
    return ok;
}
