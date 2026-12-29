#include "../networking/internal.h"

static void worker_main(void *arg) {
    Workers *ws = (Workers *)arg;
    for (;;) {
        WorkerJob *job = NULL;
        og_mutex_lock(ws->mutex);
        if (ws->stop) {
            og_mutex_unlock(ws->mutex);
            return;
        }
        for (int i = 0; i < WORKER_JOBS; i++) {
            WorkerJob *j = &ws->jobs[i];
            if (j->id && !j->running && !j->done) {
                j->running = true;
                job = j;
                break;
            }
        }
        unsigned cpu = ws->cpu_percent;
        og_mutex_unlock(ws->mutex);

        if (!job) {
            og_sleep_ms(3);
            continue;
        }

        double start = og_time();
        bool remote_job = job->remote;
        og_generate_terrain(&job->terrain, job->seed, job->cx, job->cz);
        bool valid = true;
        if (job->verify) {
            uint8_t a[32], b[32];
            og_terrain_hash(&job->terrain, a);
            og_terrain_hash(&job->expected, b);
            valid = og_equal(a, b, 32);
        }
        double elapsed = og_time() - start;

        og_mutex_lock(ws->mutex);
        job->valid = valid;
        job->elapsed = elapsed;
        job->running = false;
        job->done = true;
        og_mutex_unlock(ws->mutex);

        if (remote_job && cpu < 100) {
            unsigned share = cpu ? cpu : 1;
            double pause_ms = elapsed * (100.0 - share) / (double)share * 1000.0;
            if (pause_ms > 0) {
                unsigned ms = pause_ms >= 1000.0 ? 1000u : (unsigned)ceil(pause_ms);
                og_sleep_ms(ms);
            }
        }
    }
}

static bool workers_start(OgSession *s) {
    Workers *ws = &s->workers;
    if (!ws->mutex) ws->mutex = og_mutex_create();
    if (!ws->mutex) return false;
    unsigned wanted = OG_CLAMP(s->contribution.worker_threads, 1u, (unsigned)MAX_WORKERS);
    while (ws->count < wanted) {
        OgThread *t = og_thread_start(worker_main, ws);
        if (!t) break;
        ws->threads[ws->count++] = t;
    }
    return ws->count > 0;
}

static void workers_stop(OgSession *s) {
    Workers *ws = &s->workers;
    if (ws->mutex) {
        og_mutex_lock(ws->mutex);
        ws->stop = true;
        og_mutex_unlock(ws->mutex);
    }
    for (unsigned i = 0; i < ws->count; i++) og_thread_join(ws->threads[i]);
    ws->count = 0;
    ws->stop = false;
}

static Task *task_find(OgSession *s, uint64_t id) {
    for (int i = 0; i < MAX_TASKS; i++)
        if (s->tasks[i].state != T_FREE && s->tasks[i].id == id) return &s->tasks[i];
    return NULL;
}

static bool excluded(const Task *t, uint64_t conn) {
    for (unsigned i = 0; i < t->excluded_count; i++)
        if (t->excluded[i] == conn) return true;
    return false;
}

static void exclude(Task *t, uint64_t conn) {
    if (t->excluded_count < 4) t->excluded[t->excluded_count++] = conn;
}

static void send_cancel(OgSession *s, Task *t) {
    for (unsigned i = 0; i < t->worker_count; i++) {
        Conn *c = conn_by_id(s, t->worker[i]);
        if (!c) continue;
        OgWriter w;
        msg_init(&w, M_TASK_CANCEL);
        og_put_u64(&w, t->id);
        og_put_u32(&w, t->attempt);
        net_send(s, c, &w, true);
        og_writer_free(&w);
    }
}

static void cancel_worker_jobs(OgSession *s, uint64_t id) {
    Workers *ws = &s->workers;
    if (!ws->mutex) return;
    og_mutex_lock(ws->mutex);
    for (int i = 0; i < WORKER_JOBS; i++) {
        WorkerJob *j = &ws->jobs[i];
        if (j->id == id && !j->requester) {
            if (j->running) j->cancelled = true;
            else memset(j, 0, sizeof(*j));
        }
    }
    og_mutex_unlock(ws->mutex);
}

static unsigned remote_load(OgSession *s, uint64_t conn) {
    unsigned n = 0;
    for (int i = 0; i < MAX_TASKS; i++) {
        Task *t = &s->tasks[i];
        if (t->state != T_REMOTE) continue;
        for (unsigned j = 0; j < t->worker_count; j++)
            if (t->worker[j] == conn) n++;
    }
    return n;
}

static void send_task(OgSession *s, Task *t, Conn *c) {
    OgWriter w;
    msg_init(&w, M_TASK);
    og_put_u64(&w, t->id);
    og_put_u32(&w, t->attempt);
    og_put_u8(&w, 1); /* predefined task: terrain generation */
    og_put_u64(&w, t->seed);
    og_put_i32(&w, t->cx);
    og_put_i32(&w, t->cz);
    og_put_u16(&w, 1500);
    net_send(s, c, &w, true);
    og_writer_free(&w);
}

static bool schedule_local(OgSession *s, Task *t, bool verify) {
    Workers *ws = &s->workers;
    if (!workers_start(s)) return false;

    /* Hold the lock across initialization by creating the job here. */
    og_mutex_lock(ws->mutex);
    WorkerJob *j = NULL;
    for (int i = 0; i < WORKER_JOBS; i++) {
        if (!ws->jobs[i].id) {
            j = &ws->jobs[i];
            memset(j, 0, sizeof(*j));
            break;
        }
    }
    if (j) {
        j->id = t->id;
        j->attempt = ++t->attempt;
        j->cx = t->cx;
        j->cz = t->cz;
        j->seed = t->seed;
        j->verify = verify;
        if (verify) j->expected = t->terrain;
        t->state = verify ? T_VERIFY : T_LOCAL;
        t->deadline = og_time() + 5.0;
    }
    og_mutex_unlock(ws->mutex);
    return j != NULL;
}

static bool peer_can_compute(OgSession *s, Conn *c) {
    if (!c || c->state != C_ESTABLISHED || !c->admitted) return false;
    if (c->contribution.contribute_compute) return true;
    /* A coordinator may forward work to consenting members. */
    return !s->coordinator && c->local_id == s->server_conn && c->forwarding_tasks;
}

static void schedule(OgSession *s, Task *t) {
    Conn *choices[2] = {NULL, NULL};
    double scores[2] = {1e30, 1e30};

    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (!peer_can_compute(s, c) || excluded(t, c->local_id)) continue;
        unsigned load = remote_load(s, c->local_id);
        if (load >= 8) continue;
        double score = c->srtt * 1000.0 + load * 20.0 + c->failures * 100.0;
        score += (100.0 - c->contribution.cpu_percent) * 0.2;

        int m = og_world_member(s->world, c->key);
        if (m >= 0) {
            OgMember *p = &s->world->members[m];
            double dx = p->x / 16.0 - t->cx, dz = p->z / 16.0 - t->cz;
            score += OG_MIN(100.0, sqrt(dx * dx + dz * dz));
        }
        if (score < scores[0]) {
            choices[1] = choices[0]; scores[1] = scores[0];
            choices[0] = c; scores[0] = score;
        } else if (score < scores[1]) {
            choices[1] = c; scores[1] = score;
        }
    }

    /* If this task was forwarded by another peer, avoid sending it back into
     * a forwarding cycle. */
    if (t->requester) {
        for (int i = 0; i < 2; i++)
            if (choices[i] && choices[i]->local_id == t->requester) choices[i] = NULL;
    }

    if (choices[0]) {
        t->attempt++;
        t->state = T_REMOTE;
        t->worker_count = 0;
        t->have[0] = t->have[1] = false;
        for (int i = 0; i < 2; i++) {
            if (!choices[i]) continue;
            t->worker[t->worker_count++] = choices[i]->local_id;
            send_task(s, t, choices[i]);
        }
        t->deadline = og_time() + 1.5;
        return;
    }

    if (!schedule_local(s, t, false)) t->state = T_QUEUED;
}

static unsigned cache_limit(OgSession *s) {
    /* Leave room for worker jobs; each terrain result is roughly 2 KiB. */
    size_t bytes = (size_t)s->contribution.memory_mb * 1024 * 1024;
    size_t n = bytes / (sizeof(Task) + sizeof(WorkerJob));
    if (n > MAX_TASKS) n = MAX_TASKS;
    if (n < 8) n = 8;
    return (unsigned)n;
}

static Task *task_allocate(OgSession *s) {
    unsigned limit = cache_limit(s);
    Task *oldest = NULL;
    for (unsigned i = 0; i < limit; i++) {
        Task *t = &s->tasks[i];
        if (t->state == T_FREE) return t;
        if (t->state == T_READY && (!oldest || t->used < oldest->used)) oldest = t;
    }
    if (oldest) {
        memset(oldest, 0, sizeof(*oldest));
        return oldest;
    }
    return NULL;
}

static bool chunk_valid(int32_t cx, int32_t cz) {
    int32_t lim = OG_WORLD_LIMIT / OG_CHUNK_SIZE;
    return cx >= -lim && cx <= lim && cz >= -lim && cz <= lim;
}

bool og_session_terrain(OgSession *s, int32_t cx, int32_t cz, OgTerrain *out) {
    if (!s || !out || !s->ready || !chunk_valid(cx, cz)) return false;
    for (int i = 0; i < MAX_TASKS; i++) {
        Task *t = &s->tasks[i];
        if (t->state != T_FREE && !t->requester && t->cx == cx && t->cz == cz &&
            t->seed == s->world->seed) {
            t->used = og_time();
            if (t->state == T_READY) {
                *out = t->terrain;
                return true;
            }
            return false;
        }
    }
    Task *t = task_allocate(s);
    if (!t) return false;
    memset(t, 0, sizeof(*t));
    t->id = s->next_task++;
    t->cx = cx; t->cz = cz;
    t->seed = s->world->seed;
    t->started = t->used = og_time();
    t->state = T_QUEUED;
    schedule(s, t);
    return false;
}

void og_session_cancel_terrain(OgSession *s, int32_t cx, int32_t cz) {
    if (!s) return;
    for (int i = 0; i < MAX_TASKS; i++) {
        Task *t = &s->tasks[i];
        if (t->state != T_FREE && !t->requester && t->cx == cx && t->cz == cz) {
            if (t->state == T_REMOTE) send_cancel(s, t);
            cancel_worker_jobs(s, t->id);
            memset(t, 0, sizeof(*t));
        }
    }
}

static void complete_task(OgSession *s, Task *t, bool remote) {
    double elapsed = (og_time() - t->started) * 1000.0;
    s->stats.task_ms = elapsed;
    if (remote) s->stats.tasks_remote++;
    else s->stats.tasks_local++;
    t->state = T_READY;
    t->used = og_time();

    if (t->requester) {
        Conn *c = conn_by_id(s, t->requester);
        if (c) {
            OgWriter w;
            msg_init(&w, M_TASK_RESULT);
            og_put_u64(&w, t->request_id);
            og_put_u32(&w, t->request_attempt);
            og_terrain_encode(&t->terrain, &w);
            net_send(s, c, &w, true);
            og_writer_free(&w);
        }
        memset(t, 0, sizeof(*t));
    }
}

static void retry_task(OgSession *s, Task *t) {
    if (t->state == T_REMOTE) send_cancel(s, t);
    t->worker_count = 0;
    t->state = T_QUEUED;
    if (++t->attempts >= 4) {
        if (!schedule_local(s, t, false)) {
            /* Keep queued; the next update retries. */
        }
        return;
    }
    schedule(s, t);
}

static void send_worker_result(OgSession *s, WorkerJob *j) {
    Conn *c = conn_by_id(s, j->requester);
    if (!c || !c->admitted) return;
    OgWriter w;
    msg_init(&w, M_TASK_RESULT);
    og_put_u64(&w, j->request_id);
    og_put_u32(&w, j->attempt);
    og_terrain_encode(&j->terrain, &w);
    net_send(s, c, &w, true);
    og_writer_free(&w);
}

/* Moves a finished job out of its place, so that the workers can use it again. */
static bool take_finished(Workers *ws, WorkerJob *j, WorkerJob *out) {
    og_mutex_lock(ws->mutex);
    bool finished = j->id && j->done;
    if (finished) {
        *out = *j;
        memset(j, 0, sizeof(*j));
    }
    og_mutex_unlock(ws->mutex);
    return finished;
}

void tasks_update(OgSession *s) {
    Workers *ws = &s->workers;
    double now = og_time();

    if (ws->mutex) {
        for (int i = 0; i < WORKER_JOBS; i++) {
            WorkerJob done;
            if (!take_finished(ws, &ws->jobs[i], &done) || done.cancelled) continue;

            if (done.requester) {
                if (s->contribution.contribute_compute) send_worker_result(s, &done);
                continue;
            }
            Task *t = task_find(s, done.id);
            if (!t || t->attempt != done.attempt) continue;
            if (done.verify) {
                if (done.valid) {
                    t->terrain = done.expected;
                    complete_task(s, t, true);
                } else {
                    s->stats.tasks_rejected++;
                    s->stats.tasks_failed++;
                    for (unsigned k = 0; k < t->worker_count; k++) {
                        Conn *c = conn_by_id(s, t->worker[k]);
                        if (c) c->failures++;
                        exclude(t, t->worker[k]);
                    }
                    t->terrain = done.terrain;
                    t->worker_count = 0;
                    complete_task(s, t, false);
                }
            } else {
                t->terrain = done.terrain;
                complete_task(s, t, false);
            }
        }
    }

    for (int i = 0; i < MAX_TASKS; i++) {
        Task *t = &s->tasks[i];
        if (t->state == T_REMOTE && now > t->deadline) {
            s->stats.tasks_failed++;
            for (unsigned k = 0; k < t->worker_count; k++) exclude(t, t->worker[k]);
            retry_task(s, t);
        } else if (t->state == T_QUEUED) {
            schedule(s, t);
        } else if ((t->state == T_LOCAL || t->state == T_VERIFY) && now > t->deadline) {
            /* Local jobs remain queued if workers are busy; extend rather than
             * duplicating work that is still running. */
            t->deadline = now + 5.0;
        }
    }
}

static void refuse(OgSession *s, Conn *c, uint64_t id, uint32_t attempt) {
    OgWriter w;
    msg_init(&w, M_TASK_REFUSE);
    og_put_u64(&w, id);
    og_put_u32(&w, attempt);
    net_send(s, c, &w, true);
    og_writer_free(&w);
}

void tasks_receive(OgSession *s, Conn *c, uint8_t type, OgReader *r) {
    uint64_t id = og_get_u64(r);
    uint32_t attempt = og_get_u32(r);
    if (!r->ok || !id) { s->stats.packets_rejected++; return; }

    if (type == M_TASK) {
        uint8_t kind = og_get_u8(r);
        uint64_t seed = og_get_u64(r);
        int32_t cx = og_get_i32(r), cz = og_get_i32(r);
        uint16_t deadline = og_get_u16(r);
        if (!og_reader_done(r) || kind != 1 || !s->ready || seed != s->world->seed ||
            !chunk_valid(cx, cz) || !deadline || deadline > 10000) {
            s->stats.packets_rejected++;
            refuse(s, c, id, attempt);
            return;
        }

        Workers *ws = &s->workers;
        if (s->contribution.contribute_compute) {
            if (!workers_start(s)) { refuse(s, c, id, attempt); return; }
            og_mutex_lock(ws->mutex);
            bool duplicate = false;
            WorkerJob *slot = NULL;
            unsigned remote = 0;
            for (int i = 0; i < WORKER_JOBS; i++) {
                WorkerJob *j = &ws->jobs[i];
                if (j->id && j->requester == c->local_id && j->request_id == id &&
                    j->attempt == attempt) duplicate = true;
                if (j->id && j->requester) remote++;
                if (!j->id && !slot) slot = j;
            }
            unsigned limit = WORKER_JOBS;
            size_t memory_jobs = (size_t)s->contribution.memory_mb * 1024 * 1024 /
                                 (sizeof(WorkerJob) * 4);
            if (memory_jobs < limit) limit = (unsigned)memory_jobs;

            if (!duplicate && slot && remote < limit) {
                memset(slot, 0, sizeof(*slot));
                slot->id = s->next_task++;
                slot->attempt = attempt;
                slot->cx = cx; slot->cz = cz; slot->seed = seed;
                slot->remote = true;
                slot->requester = c->local_id;
                slot->request_id = id;
            } else if (!duplicate) slot = NULL;
            og_mutex_unlock(ws->mutex);
            if (duplicate) s->stats.duplicates++;
            else if (!slot) refuse(s, c, id, attempt);
            return;
        }

        /* Forward client requests to consenting members when this node is the
         * coordinator and does not itself contribute computation. */
        if (s->coordinator && c->admitted) {
            for (int i = 0; i < MAX_TASKS; i++) {
                Task *t = &s->tasks[i];
                if (t->state != T_FREE && t->requester == c->local_id &&
                    t->request_id == id && t->request_attempt == attempt) {
                    s->stats.duplicates++;
                    return;
                }
            }
            bool available = false;
            for (int i = 0; i < MAX_CONNS; i++) {
                Conn *o = s->conns[i];
                if (o && o != c && o->state == C_ESTABLISHED && o->admitted &&
                    o->contribution.contribute_compute) available = true;
            }
            if (available) {
                Task *t = task_allocate(s);
                if (t) {
                    memset(t, 0, sizeof(*t));
                    t->id = s->next_task++;
                    t->cx = cx; t->cz = cz; t->seed = seed;
                    t->requester = c->local_id;
                    t->request_id = id;
                    t->request_attempt = attempt;
                    t->started = t->used = og_time();
                    t->state = T_QUEUED;
                    exclude(t, c->local_id);
                    schedule(s, t);
                    return;
                }
            }
        }
        refuse(s, c, id, attempt);
        return;
    }

    if (type == M_TASK_CANCEL) {
        if (!og_reader_done(r)) return;
        Workers *ws = &s->workers;
        if (ws->mutex) {
            og_mutex_lock(ws->mutex);
            for (int i = 0; i < WORKER_JOBS; i++) {
                WorkerJob *j = &ws->jobs[i];
                if (j->id && j->requester == c->local_id && j->request_id == id &&
                    j->attempt == attempt) {
                    if (j->running) j->cancelled = true;
                    else memset(j, 0, sizeof(*j));
                }
            }
            og_mutex_unlock(ws->mutex);
        }
        for (int i = 0; i < MAX_TASKS; i++) {
            Task *t = &s->tasks[i];
            if (t->state != T_FREE && t->requester == c->local_id &&
                t->request_id == id && t->request_attempt == attempt) {
                if (t->state == T_REMOTE) send_cancel(s, t);
                cancel_worker_jobs(s, t->id);
                memset(t, 0, sizeof(*t));
            }
        }
        return;
    }

    Task *t = task_find(s, id);
    if (!t || t->attempt != attempt || t->state != T_REMOTE) {
        s->stats.duplicates++;
        return;
    }
    int slot = -1;
    for (unsigned i = 0; i < t->worker_count; i++)
        if (t->worker[i] == c->local_id) slot = (int)i;
    if (slot < 0) {
        s->stats.packets_rejected++;
        return;
    }

    if (type == M_TASK_REFUSE) {
        if (!og_reader_done(r)) return;
        exclude(t, c->local_id);
        retry_task(s, t);
        return;
    }

    if (type == M_TASK_RESULT) {
        OgTerrain terrain;
        bool ok = og_terrain_decode(&terrain, r) && og_reader_done(r) &&
                  terrain.cx == t->cx && terrain.cz == t->cz && terrain.seed == t->seed;
        if (!ok) {
            s->stats.tasks_rejected++;
            c->failures++;
            exclude(t, c->local_id);
            retry_task(s, t);
            return;
        }
        if (t->have[slot]) {
            s->stats.duplicates++;
            return;
        }
        og_terrain_hash(&terrain, t->results[slot]);
        t->have[slot] = true;

        if (t->worker_count == 2) {
            int other = 1 - slot;
            if (!t->have[other]) {
                t->terrain = terrain;
                return;
            }
            if (og_equal(t->results[0], t->results[1], 32)) {
                uint8_t random = 0;
                bool audit = !og_random(&random, 1) || (random % 8 == 0);
                t->terrain = terrain;
                if (audit) {
                    if (!schedule_local(s, t, true)) {
                        /* If verification cannot be queued, recompute locally later. */
                        t->state = T_QUEUED;
                        t->worker_count = 0;
                    }
                } else {
                    complete_task(s, t, true);
                }
                return;
            }
            s->stats.tasks_rejected++;
            t->terrain = terrain;
            if (!schedule_local(s, t, true)) retry_task(s, t);
            return;
        }

        t->terrain = terrain;
        if (!schedule_local(s, t, true)) {
            /* Local verification is required when only one remote worker replied. */
            t->worker_count = 0;
            t->state = T_QUEUED;
        }
    }
}

void tasks_disconnect(OgSession *s, Conn *c) {
    for (int i = 0; i < MAX_TASKS; i++) {
        Task *t = &s->tasks[i];
        if (t->state == T_FREE) continue;
        if (t->requester == c->local_id) {
            if (t->state == T_REMOTE) send_cancel(s, t);
            cancel_worker_jobs(s, t->id);
            memset(t, 0, sizeof(*t));
            continue;
        }
        if (t->state == T_REMOTE) {
            for (unsigned k = 0; k < t->worker_count; k++) {
                if (t->worker[k] == c->local_id) {
                    exclude(t, c->local_id);
                    retry_task(s, t);
                    break;
                }
            }
        }
    }

    Workers *ws = &s->workers;
    if (ws->mutex) {
        og_mutex_lock(ws->mutex);
        for (int i = 0; i < WORKER_JOBS; i++) {
            WorkerJob *j = &ws->jobs[i];
            if (j->id && j->requester == c->local_id) {
                if (j->running) j->cancelled = true;
                else memset(j, 0, sizeof(*j));
            }
        }
        og_mutex_unlock(ws->mutex);
    }
}

void tasks_contribution(OgSession *s) {
    Workers *ws = &s->workers;
    if (ws->mutex) {
        og_mutex_lock(ws->mutex);
        ws->cpu_percent = s->contribution.cpu_percent;
        og_mutex_unlock(ws->mutex);
    }

    /* Restarting the pool applies a changed worker count. Pending local tasks
     * are requeued on the next update. */
    if (ws->count && ws->count != s->contribution.worker_threads) {
        workers_stop(s);
        og_mutex_lock(ws->mutex);
        memset(ws->jobs, 0, sizeof(ws->jobs));
        og_mutex_unlock(ws->mutex);
        for (int i = 0; i < MAX_TASKS; i++) {
            Task *t = &s->tasks[i];
            if (t->state == T_LOCAL || t->state == T_VERIFY) t->state = T_QUEUED;
        }
    }

    if (!s->contribution.contribute_compute && ws->mutex) {
        og_mutex_lock(ws->mutex);
        for (int i = 0; i < WORKER_JOBS; i++) {
            WorkerJob *j = &ws->jobs[i];
            if (j->id && j->requester) {
                if (j->running) j->cancelled = true;
                else memset(j, 0, sizeof(*j));
            }
        }
        og_mutex_unlock(ws->mutex);
    }
}

void tasks_destroy(OgSession *s) {
    workers_stop(s);
    if (s->workers.mutex) og_mutex_destroy(s->workers.mutex);
    s->workers.mutex = NULL;
}
