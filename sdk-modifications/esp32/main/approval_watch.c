/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/*
 * Stage B diagnostics (see approval_watch.h): a standing POST
 * /chat/subscribe over the daemon requests on Link's Noise session, in the
 * exact wire shape Muse's own chat uses (muse_chat_link.c): headers
 * x-request-id / x-app-id: hatch-web / Content-Type: application/json /
 * Accept: application/x-ndjson, opened with end_body=false and the body
 * "{}" sent after. Whether the VM daemon accepts a standing subscription
 * outside a voice turn, and when it re-sends approvals.snapshot, is what
 * stage B measures; every open, refusal, end and snapshot is logged under
 * the DIAG tag.
 *
 * The reply is NDJSON and a snapshot line can run past 100 KB, so the
 * body is never buffered: a small streaming scanner walks each line as
 * its chunks arrive and, per line, reports the event name and, for
 * approvals.snapshot, the element counts of the payload's two arrays
 * (see below). Strings are tracked with their escapes, so braces and
 * keys nested inside approval text (or inside a nested object) are
 * never mistaken for structure. Approval ids and text are neither
 * stored nor logged.
 *
 * Diag9 counts the daemon's real snapshot shape, measured on hardware
 * with diag8's structural dump: the root is {event, payload} and the
 * payload holds emitted_at_ms plus two arrays — "pending_approvals"
 * (still awaiting a decision) and "recent_approvals" (a long history,
 * which is what makes the line ~105 KB). There is no "approvals" key.
 * The scanner counts the elements of each array and logs
 * "approvals.snapshot pending=<n> recent=<n>"; a snapshot line whose
 * payload has no pending_approvals array is a parse failure. A short
 * structural dump (root keys, payload keys, line stats — key names
 * and value types only) still follows each snapshot line.
 *
 * Stage C (display): each successfully counted snapshot also feeds the
 * pending count to led_status_set_alert_count(), which shows it as a
 * warning banner on display backends while it is above zero.
 *
 * Stage E (working indicator): the same stream also carries the main
 * chat session's agent.status events and every session's
 * sessions.updated events (measured with the statusprobe diagnostic;
 * research/stage-e-measurements.md). agent.status gives the main
 * session's busy state directly (activity_code: online/idle are rest,
 * anything else is work). sessions.updated carries one session's
 * record per change; a status of "running" marks that session busy,
 * but no closing update is sent, so side-session busy is held for
 * AW_SIDE_BUSY_MS from the last "running" update. The two sources and
 * the main session's phase go to led_status_set_agent_state().
 * task.status is not used: for
 * the main session it duplicates agent.status, and tasks.updated
 * proved unrelated to agent execution in measurement.
 */

#include "approval_watch.h"

#if CONFIG_HOMEHUB_DAEMON_REQUESTS

#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led_status.h"
#include "noise_control.h"

#define AW_REOPEN_MS     5000    /* after a stream ends, open it again */
#define AW_OPEN_RETRY_MS 10000   /* the session is down or busy: wait, retry */
#define AW_SEND_WAIT_MS  200     /* as muse_chat_link.c's SEND_WAIT_MS */

/* ---- The streaming line scanner ---------------------------------------------
 * Session-task only (it runs inside the request callback). O(1) memory:
 * one level record per open container and the first AW_STR_CAP-1 bytes of
 * the string being read, which covers every key and value matched here. */

#define AW_MAX_DEPTH 12
#define AW_STR_CAP   24   /* "approvals.snapshot" is 18 */

enum { AW_KEY_OTHER, AW_KEY_EVENT, AW_KEY_TYPE, AW_KEY_PAYLOAD, AW_KEY_PENDING_APPR, AW_KEY_RECENT_APPR,
       AW_KEY_ACTIVITY_CODE, AW_KEY_STATUS };
enum { AW_ROLE_NONE, AW_ROLE_PAYLOAD, AW_ROLE_PENDING, AW_ROLE_RECENT };
enum { AW_VT_UNKNOWN, AW_VT_OBJECT, AW_VT_ARRAY, AW_VT_STRING, AW_VT_NUMBER, AW_VT_BOOL, AW_VT_NULL };

#define AW_STRUCT_MAX   48   /* key records kept per line (levels 0..1) */

/* One recorded key: its name (unless it could not be matched), the type
 * of its value once the value begins, and the key its container is the
 * value of ("" at the root). Only levels 0..1 are recorded: the dump
 * prints the root keys and the payload's keys, nothing deeper. */
typedef struct {
    uint8_t level;         /* lvl[] index of the containing object */
    uint8_t vtype;         /* AW_VT_* of the value */
    bool key_bad;          /* too long or escaped: the name is not kept */
    char key[AW_STR_CAP];
    char parent[AW_STR_CAP];
    bool parent_bad;
} aw_struct_rec_t;

typedef struct {
    uint8_t role;          /* AW_ROLE_* of this container */
    bool is_object;
    bool expect_key;       /* objects: the next string is a key */
    uint8_t last_key;      /* AW_KEY_* of this object's last completed key */
    bool elem_started;     /* arrays: a value has begun since '[' or ',' */
    int8_t pending_rec;    /* struct record awaiting its value's type, or -1 */
    char label[AW_STR_CAP];       /* the key this container is the value of */
    bool label_bad;
    char last_key_text[AW_STR_CAP];
    bool last_key_bad;
} aw_level_t;

typedef struct {
    aw_level_t lvl[AW_MAX_DEPTH];
    int depth;             /* open containers held in lvl[] */
    int over;              /* open containers past AW_MAX_DEPTH (untracked) */
    bool in_string;
    bool escaped;
    bool str_is_key;       /* the string being read is an object key */
    int str_level;         /* lvl[] index of the string's container */
    bool str_tracked;      /* the string began within the tracked depth */
    char str[AW_STR_CAP];
    size_t str_len;
    bool str_long;         /* longer than the capture: matches nothing */
    bool str_dirty;        /* has an escape we don't decode: matches nothing */
    size_t line_bytes;     /* since the last newline (overlong-line guard) */
    /* The line being read: */
    char event[32];
    char type[16];
    bool have_event, have_type;
    bool saw_pending;      /* this line opened payload.pending_approvals[] */
    unsigned pending, recent;
    /* The working indicator (stage E): payload-level state codes. */
    char activity_code[AW_STR_CAP];
    char status_str[AW_STR_CAP];
    bool have_activity_code, have_status_str;
    /* Distinct "status" values nested at levels 2..3 (sessions.updated
     * carries its session record one level down). */
    char deep_status[3][AW_STR_CAP];
    uint8_t deep_status_count;      /* distinct values kept (max 3) */
    unsigned deep_status_keys;      /* status keys seen at levels 2..3 */
    /* The structural dump (snapshot lines): */
    aw_struct_rec_t st[AW_STRUCT_MAX];
    int st_count;
    bool st_overflow;      /* more recordable keys than AW_STRUCT_MAX */
    unsigned key_count[4]; /* keys completed per level 0..3 */
    unsigned badkeys;      /* recordable keys that could not be matched */
    int max_depth;         /* deepest container nesting on this line */
} aw_scan_t;

static void aw_line_reset(aw_scan_t *s)
{
    s->depth = 0;
    s->over = 0;
    s->in_string = false;
    s->escaped = false;
    s->line_bytes = 0;
    s->event[0] = s->type[0] = 0;
    s->have_event = s->have_type = false;
    s->saw_pending = false;
    s->pending = s->recent = 0;
    s->activity_code[0] = s->status_str[0] = 0;
    s->have_activity_code = s->have_status_str = false;
    s->deep_status_count = 0;
    s->deep_status_keys = 0;
    s->st_count = 0;
    s->st_overflow = false;
    memset(s->key_count, 0, sizeof(s->key_count));
    s->badkeys = 0;
    s->max_depth = 0;
}

static void aw_scan_reset(aw_scan_t *s)
{
    memset(s, 0, sizeof(*s));
    aw_line_reset(s);
}

static bool aw_str_is(const aw_scan_t *s, const char *want)
{
    return !s->str_long && !s->str_dirty && !strcmp(s->str, want);
}

static const char *aw_vt_name(uint8_t vt)
{
    switch (vt) {
    case AW_VT_OBJECT: return "object";
    case AW_VT_ARRAY:  return "array";
    case AW_VT_STRING: return "string";
    case AW_VT_NUMBER: return "number";
    case AW_VT_BOOL:   return "bool";
    case AW_VT_NULL:   return "null";
    default:           return "?";
    }
}

/* A value of type vt begins inside lvl[idx]: complete the struct record
 * that its key left pending. A no-op once the pending slot is consumed,
 * so a scalar's later bytes and any value without a recorded key are
 * harmless. */
static void aw_value_type(aw_scan_t *s, int idx, uint8_t vt)
{
    aw_level_t *lvl = &s->lvl[idx];
    if (lvl->pending_rec >= 0) {
        s->st[lvl->pending_rec].vtype = vt;
        lvl->pending_rec = -1;
    }
}

static void aw_cat(char *buf, size_t cap, size_t *off, const char *fmt, ...)
{
    if (*off >= cap) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *off, cap - *off, fmt, ap);
    va_end(ap);
    if (n > 0) {
        *off += (size_t)n;
    }
}

/* A value (string, container or scalar) begins inside lvl[idx]. In one
 * of the two counted arrays this is the start of a direct element —
 * whatever its type — so the array's count goes up, once per element. */
static void aw_value_begins(aw_scan_t *s, int idx)
{
    aw_level_t *parent = &s->lvl[idx];
    if (!parent->is_object && !parent->elem_started) {
        parent->elem_started = true;
        if (parent->role == AW_ROLE_PENDING) {
            s->pending++;
        } else if (parent->role == AW_ROLE_RECENT) {
            s->recent++;
        }
    }
}

static void aw_string_done(aw_scan_t *s)
{
    if (!s->str_tracked || s->str_level < 0) {
        return;
    }
    aw_level_t *lvl = &s->lvl[s->str_level];
    if (s->str_is_key) {
        lvl->last_key = aw_str_is(s, "event")             ? AW_KEY_EVENT
                        : aw_str_is(s, "type")            ? AW_KEY_TYPE
                        : aw_str_is(s, "payload")         ? AW_KEY_PAYLOAD
                        : aw_str_is(s, "pending_approvals") ? AW_KEY_PENDING_APPR
                        : aw_str_is(s, "recent_approvals")  ? AW_KEY_RECENT_APPR
                        : aw_str_is(s, "activity_code")     ? AW_KEY_ACTIVITY_CODE
                        : aw_str_is(s, "status")            ? AW_KEY_STATUS
                                                            : AW_KEY_OTHER;
        bool key_bad = s->str_long || s->str_dirty;
        if (key_bad) {
            lvl->last_key_text[0] = 0;
            lvl->last_key_bad = true;
        } else {
            strlcpy(lvl->last_key_text, s->str, sizeof(lvl->last_key_text));
            lvl->last_key_bad = false;
        }
        if (s->str_level <= 3) {
            s->key_count[s->str_level]++;
        }
        if (s->str_level <= 1) {
            if (key_bad) {
                s->badkeys++;
            }
            if (s->st_count < AW_STRUCT_MAX) {
                aw_struct_rec_t *r = &s->st[s->st_count];
                r->level = (uint8_t)s->str_level;
                r->vtype = AW_VT_UNKNOWN;
                r->key_bad = key_bad;
                if (key_bad) {
                    r->key[0] = 0;
                } else {
                    strlcpy(r->key, s->str, sizeof(r->key));
                }
                strlcpy(r->parent, lvl->label, sizeof(r->parent));
                r->parent_bad = lvl->label_bad;
                lvl->pending_rec = (int8_t)s->st_count;
                s->st_count++;
            } else {
                s->st_overflow = true;
                lvl->pending_rec = -1;
            }
        }
        return;
    }
    if (!lvl->is_object) {
        return;   /* a string element of an array: nothing to read */
    }
    if (s->str_level == 0 && lvl->last_key == AW_KEY_EVENT) {
        strlcpy(s->event, s->str, sizeof(s->event));
        s->have_event = true;
    } else if (s->str_level == 0 && lvl->last_key == AW_KEY_TYPE) {
        strlcpy(s->type, s->str, sizeof(s->type));
        s->have_type = true;
    }
    /* Stage E: the payload's own state codes. The role guard keeps keys
     * nested inside the payload's sub-objects (and inside the counted
     * arrays' elements, which return earlier) from being picked up,
     * and only clean, short values are state codes worth recording. */
    if (lvl->role == AW_ROLE_PAYLOAD && !s->str_long && !s->str_dirty) {
        if (lvl->last_key == AW_KEY_ACTIVITY_CODE) {
            strlcpy(s->activity_code, s->str, sizeof(s->activity_code));
            s->have_activity_code = true;
        } else if (lvl->last_key == AW_KEY_STATUS) {
            strlcpy(s->status_str, s->str, sizeof(s->status_str));
            s->have_status_str = true;
        }
    }
    /* Stage E: "status" values nested at levels 2..3 (inside a payload
     * child object or an array element). sessions.updated carries its
     * session record one level down, with the session's status inside.
     * Distinct values only, read at line end. */
    if ((s->str_level == 2 || s->str_level == 3) && lvl->last_key == AW_KEY_STATUS
        && !s->str_long && !s->str_dirty) {
        s->deep_status_keys++;
        bool known = false;
        for (int i = 0; i < s->deep_status_count; i++) {
            if (!strcmp(s->deep_status[i], s->str)) {
                known = true;
                break;
            }
        }
        if (!known && s->deep_status_count < 3) {
            strlcpy(s->deep_status[s->deep_status_count++], s->str, AW_STR_CAP);
        }
    }
}

/* The structural dump of a snapshot line: key names and value types
 * only — no values, no ids, no text. Runs on the session task, like the
 * rest of the scanner, so a static line buffer is safe. */
static void aw_struct_dump(aw_scan_t *s)
{
    static char buf[768];
    size_t off;
    bool any;

    /* Root keys (level 0), in order of appearance. */
    off = 0;
    buf[0] = 0;
    aw_cat(buf, sizeof(buf), &off, "struct root:");
    any = false;
    for (int i = 0; i < s->st_count; i++) {
        const aw_struct_rec_t *r = &s->st[i];
        if (r->level != 0) {
            continue;
        }
        any = true;
        aw_cat(buf, sizeof(buf), &off, " %s:%s", r->key_bad ? "<unmatched>" : r->key,
               aw_vt_name(r->vtype));
    }
    if (!any) {
        aw_cat(buf, sizeof(buf), &off, " (none)");
    }
    ESP_LOGI("DIAG", "%s", buf);

    /* "payload": present? of what type? and, if an object, its keys. */
    const aw_struct_rec_t *payload = NULL;
    for (int i = 0; i < s->st_count; i++) {
        const aw_struct_rec_t *r = &s->st[i];
        if (r->level == 0 && !r->key_bad && !strcmp(r->key, "payload")) {
            payload = r;
            break;
        }
    }
    if (payload) {
        ESP_LOGI("DIAG", "struct payload: %s", aw_vt_name(payload->vtype));
    } else {
        ESP_LOGI("DIAG", "struct payload: not matched");
    }
    if (payload && payload->vtype == AW_VT_OBJECT) {
        off = 0;
        buf[0] = 0;
        aw_cat(buf, sizeof(buf), &off, "struct payload keys:");
        any = false;
        for (int i = 0; i < s->st_count; i++) {
            const aw_struct_rec_t *r = &s->st[i];
            if (r->level != 1 || r->parent_bad || strcmp(r->parent, "payload")) {
                continue;
            }
            any = true;
            aw_cat(buf, sizeof(buf), &off, " %s:%s", r->key_bad ? "<unmatched>" : r->key,
                   aw_vt_name(r->vtype));
        }
        if (!any) {
            aw_cat(buf, sizeof(buf), &off, " (none)");
        }
        ESP_LOGI("DIAG", "%s", buf);
    }

    ESP_LOGI("DIAG", "struct line: bytes=%zu maxdepth=%d enddepth=%d keys=%u/%u/%u/%u badkeys=%u%s",
             s->line_bytes, s->max_depth, s->depth + s->over, s->key_count[0], s->key_count[1],
             s->key_count[2], s->key_count[3], s->badkeys, s->st_overflow ? " overflow" : "");
}

/* ---- The working indicator (stage E; stage H adds the phase and the
 * source split) --------------------------------------------------------------
 * Two busy sources, reported by aw_busy_update(): the main session's
 * agent.status (exact, event-driven, with its activity_code mapped to a
 * display phase) and any other session's sessions.updated "running"
 * (held for AW_SIDE_BUSY_MS, since no closing update is sent). Written
 * by the scanner (session task) and read by the watch task for the
 * window lapse; the reported state only ever moves toward the
 * recomputed value, so a race costs at most one watch tick. */

#define AW_SIDE_BUSY_MS 120000   /* side-session busy hold: 120 s */

static volatile bool s_main_busy;
static volatile led_agent_phase_t s_main_phase;
static volatile int64_t s_side_until_ms;   /* esp_timer ms; 0 = none */
static bool s_rep_main, s_rep_side, s_rep_any;
static led_agent_phase_t s_rep_phase;

static bool aw_status_terminal(const char *st)
{
    return !strcmp(st, "completed") || !strcmp(st, "failed") || !strcmp(st, "errored")
           || !strcmp(st, "cancelled") || !strcmp(st, "canceled") || !strcmp(st, "done")
           || !strcmp(st, "error") || !strcmp(st, "idle");
}

/* Map an agent.status activity_code onto the display vocabulary. Only
 * called for codes already known not to be "online"/"idle"; anything
 * unrecognised falls back to the generic WORKING. */
static led_agent_phase_t aw_phase_from_code(const char *code)
{
    if (!strcmp(code, "responding"))  return LED_AGENT_PHASE_REPLYING;
    if (!strcmp(code, "thinking"))    return LED_AGENT_PHASE_THINKING;
    if (!strcmp(code, "researching")) return LED_AGENT_PHASE_RESEARCHING;
    if (!strcmp(code, "planning"))    return LED_AGENT_PHASE_PLANNING;
    if (!strcmp(code, "processing"))  return LED_AGENT_PHASE_PROCESSING;
    if (!strcmp(code, "generating"))  return LED_AGENT_PHASE_GENERATING;
    if (!strcmp(code, "executing"))   return LED_AGENT_PHASE_EXECUTING;
    if (!strcmp(code, "listening"))   return LED_AGENT_PHASE_LISTENING;
    if (!strcmp(code, "speaking"))    return LED_AGENT_PHASE_SPEAKING;
    return LED_AGENT_PHASE_WORKING;
}

static void aw_busy_update(void)
{
    bool side = s_side_until_ms
                && esp_timer_get_time() / 1000 < s_side_until_ms;
    led_agent_phase_t phase = s_main_busy ? s_main_phase
                                          : LED_AGENT_PHASE_NONE;
    if (s_main_busy != s_rep_main || side != s_rep_side
        || phase != s_rep_phase) {
        s_rep_main = s_main_busy;
        s_rep_side = side;
        s_rep_phase = phase;
        led_status_set_agent_state(s_main_busy, side, phase);
    }
    bool any = s_main_busy || side;
    if (any != s_rep_any) {
        s_rep_any = any;
        ESP_LOGI("DIAG", "busy: %s", any ? "on" : "off");
    }
}

/* The stream ended or is being replaced: no busy state may outlive it. */
static void aw_busy_clear(void)
{
    s_main_busy = false;
    s_main_phase = LED_AGENT_PHASE_NONE;
    s_side_until_ms = 0;
    aw_busy_update();
}

static void aw_line_done(aw_scan_t *s)
{
    if (s->have_event) {
        ESP_LOGI("DIAG", "event %s", s->event);
        if (!strcmp(s->event, "approvals.snapshot")) {
            if (s->saw_pending) {
                ESP_LOGI("DIAG", "approvals.snapshot pending=%u recent=%u", s->pending, s->recent);
                /* Stage C: the count goes to the screen as well (the
                 * pending-approval banner). A parse failure leaves the
                 * display as it was. */
                led_status_set_alert_count((int)s->pending);
            } else {
                ESP_LOGW("DIAG", "approvals.snapshot parse failed");
            }
            aw_struct_dump(s);
        }
        if (!strcmp(s->event, "agent.status")) {
            /* The main session's activity: activity_code rules (the
             * SDK's own derivation), with the status fallback using the
             * widest terminal set so a turn end cannot stick. Stage H:
             * the code also picks the phase word for the working strip;
             * the fallback has no code, so it uses the generic phase. */
            if (s->have_activity_code) {
                s_main_busy = strcmp(s->activity_code, "online") != 0
                              && strcmp(s->activity_code, "idle") != 0;
                s_main_phase = s_main_busy
                    ? aw_phase_from_code(s->activity_code)
                    : LED_AGENT_PHASE_NONE;
            } else if (s->have_status_str) {
                s_main_busy = !aw_status_terminal(s->status_str);
                s_main_phase = s_main_busy ? LED_AGENT_PHASE_WORKING
                                           : LED_AGENT_PHASE_NONE;
            }
            aw_busy_update();
        }
        if (!strcmp(s->event, "sessions.updated")) {
            /* A session record whose status is "running": hold the
             * side-session busy window from now. No closing update is
             * ever sent, so the window simply lapses. */
            for (int i = 0; i < s->deep_status_count; i++) {
                if (!strcmp(s->deep_status[i], "running")) {
                    s_side_until_ms = esp_timer_get_time() / 1000 + AW_SIDE_BUSY_MS;
                    break;
                }
            }
            aw_busy_update();
        }
    } else if (s->have_type) {
        ESP_LOGI("DIAG", "event type=%s", s->type);
    }
    aw_line_reset(s);
}

static void aw_feed_byte(aw_scan_t *s, uint8_t c)
{
    if (c == '\n' && !s->in_string) {
        aw_line_done(s);
        return;
    }
    if (++s->line_bytes > (1u << 20)) {
        /* No line of this stream is a megabyte: the framing is lost.
         * Start over at the next byte rather than scan garbage forever. */
        ESP_LOGW("DIAG", "scanner reset: a line ran past 1 MB");
        aw_line_reset(s);
    }
    if (s->in_string) {
        if (s->escaped) {
            s->escaped = false;
            if (c == '"' || c == '\\' || c == '/') {
                if (s->str_len < AW_STR_CAP - 1) {
                    s->str[s->str_len++] = (char)c;
                    s->str[s->str_len] = 0;
                } else {
                    s->str_long = true;
                }
            } else {
                s->str_dirty = true;   /* \n, \uXXXX, ...: never a match */
            }
        } else if (c == '\\') {
            s->escaped = true;
        } else if (c == '"') {
            s->in_string = false;
            aw_string_done(s);
        } else if (s->str_len < AW_STR_CAP - 1) {
            s->str[s->str_len++] = (char)c;
            s->str[s->str_len] = 0;
        } else {
            s->str_long = true;
        }
        return;
    }
    switch (c) {
    case '"':
        if (s->depth > 0 && s->over == 0) {
            aw_value_begins(s, s->depth - 1);
        }
        s->in_string = true;
        s->escaped = false;
        s->str_len = 0;
        s->str[0] = 0;
        s->str_long = s->str_dirty = false;
        s->str_tracked = s->over == 0 && s->depth > 0;
        s->str_level = s->depth - 1;
        s->str_is_key = s->str_tracked && s->lvl[s->str_level].is_object
                        && s->lvl[s->str_level].expect_key;
        if (!s->str_is_key && s->str_tracked && s->str_level >= 0
            && s->lvl[s->str_level].is_object) {
            aw_value_type(s, s->str_level, AW_VT_STRING);
        }
        break;
    case '{':
    case '[': {
        if (s->depth > 0 && s->over == 0) {
            aw_value_begins(s, s->depth - 1);
            if (s->lvl[s->depth - 1].is_object) {
                aw_value_type(s, s->depth - 1, c == '{' ? AW_VT_OBJECT : AW_VT_ARRAY);
            }
        }
        if (s->over > 0 || s->depth >= AW_MAX_DEPTH) {
            s->over++;
            if (s->depth + s->over > s->max_depth) {
                s->max_depth = s->depth + s->over;
            }
            break;
        }
        uint8_t role = AW_ROLE_NONE;
        char label[AW_STR_CAP];
        bool label_bad = false;
        label[0] = 0;
        if (s->depth > 0) {
            aw_level_t *parent = &s->lvl[s->depth - 1];
            if (parent->is_object) {
                if (s->depth - 1 == 0 && parent->last_key == AW_KEY_PAYLOAD && c == '{') {
                    role = AW_ROLE_PAYLOAD;
                } else if (parent->role == AW_ROLE_PAYLOAD && c == '['
                           && parent->last_key == AW_KEY_PENDING_APPR) {
                    role = AW_ROLE_PENDING;
                    s->saw_pending = true;
                } else if (parent->role == AW_ROLE_PAYLOAD && c == '['
                           && parent->last_key == AW_KEY_RECENT_APPR) {
                    role = AW_ROLE_RECENT;
                }
            }
            /* How this container was reached, for the structural dump. */
            if (parent->is_object) {
                strlcpy(label, parent->last_key_text, sizeof(label));
                label_bad = parent->last_key_bad;
            } else {
                strlcpy(label, "[]", sizeof(label));
            }
        }
        aw_level_t *lvl = &s->lvl[s->depth++];
        lvl->role = role;
        lvl->is_object = c == '{';
        lvl->expect_key = lvl->is_object;
        lvl->last_key = AW_KEY_OTHER;
        lvl->elem_started = false;
        lvl->pending_rec = -1;
        strlcpy(lvl->label, label, sizeof(lvl->label));
        lvl->label_bad = label_bad;
        lvl->last_key_text[0] = 0;
        lvl->last_key_bad = false;
        if (s->depth + s->over > s->max_depth) {
            s->max_depth = s->depth + s->over;
        }
        break;
    }
    case '}':
    case ']':
        if (s->over > 0) {
            s->over--;
        } else if (s->depth > 0) {
            s->depth--;
        }
        break;
    case ':':
        if (s->over == 0 && s->depth > 0 && s->lvl[s->depth - 1].is_object) {
            s->lvl[s->depth - 1].expect_key = false;
        }
        break;
    case ',':
        if (s->over == 0 && s->depth > 0) {
            aw_level_t *top = &s->lvl[s->depth - 1];
            if (top->is_object) {
                top->expect_key = true;
            } else {
                top->elem_started = false;
            }
        }
        break;
    case ' ':
    case '\t':
    case '\r':
        break;
    default:
        /* A scalar's first byte (digit, '-', 't', 'f', 'n'): the start of
         * an array element. Later bytes find elem_started already set. */
        if (s->depth > 0 && s->over == 0) {
            aw_value_begins(s, s->depth - 1);
            if (s->lvl[s->depth - 1].is_object) {
                aw_value_type(s, s->depth - 1,
                              c == 't' || c == 'f' ? AW_VT_BOOL
                              : c == 'n'           ? AW_VT_NULL
                                                   : AW_VT_NUMBER);
            }
        }
        break;
    }
}

static void aw_scan_feed(aw_scan_t *s, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        aw_feed_byte(s, data[i]);
    }
}

/* ---- The standing subscription ----------------------------------------------
 * The callback runs on the session task; the watch task owns opening and
 * reopening. A generation guards both, as in session_image.c: a callback
 * for a stream the task has already replaced is dropped. */

static aw_scan_t s_scan;         /* the callback's alone */
static int s_http_status;        /* the callback's alone */
static uint32_t s_gen;           /* bumped by the watch task per (re)open */
static volatile bool s_stream_done;

static const char *aw_end_reason(int status)
{
    switch (status) {
    case NOISE_CTRL_REQ_TOO_LARGE:
        return "a reply frame exceeded this board's buffers";
    case NOISE_CTRL_REQ_NO_SESSION:
        return "no session";
    default:
        return "the request was reset or the session ended";
    }
}

static void aw_on_frame(void *ctx, int status, const uint8_t *data, size_t len, bool end)
{
    if ((uint32_t)(uintptr_t)ctx != s_gen) {
        return;
    }
    if (status > 0) {
        s_http_status = status;
        aw_scan_reset(&s_scan);
        aw_busy_clear();   /* a new stream starts from a clean slate */
        if (status == 200) {
            ESP_LOGI("DIAG", "subscribe live: HTTP 200");
        } else {
            ESP_LOGW("DIAG", "subscribe refused: HTTP %d", status);
        }
    }
    if (len && s_http_status == 200) {
        aw_scan_feed(&s_scan, data, len);
    }
    /* Re-check the generation before reporting the end: the watch task may
     * already have replaced this stream while this callback was running. */
    if (status < 0) {
        ESP_LOGW("DIAG", "subscribe ended: %d (%s)", status, aw_end_reason(status));
        if ((uint32_t)(uintptr_t)ctx == s_gen) {
            aw_busy_clear();
            s_stream_done = true;
        }
    } else if (end) {
        ESP_LOGI("DIAG", "subscribe ended: the daemon closed the stream");
        if ((uint32_t)(uintptr_t)ctx == s_gen) {
            aw_busy_clear();
            s_stream_done = true;
        }
    }
}

static void aw_task(void *arg)
{
    (void)arg;
    unsigned open_fails = 0;
    for (;;) {
        uint32_t gen = ++s_gen;
        s_stream_done = false;
        s_http_status = 0;
        char req_id[40];
        snprintf(req_id, sizeof(req_id), "muse-%08" PRIx32 "-%08" PRIx32, esp_random(), esp_random());
        const char *headers[] = { "x-request-id", req_id, "x-app-id", "hatch-web",
                                  "Content-Type", "application/json",
                                  "Accept", "application/x-ndjson", NULL };
        int64_t id = noise_ctrl_req_open("POST", "/chat/subscribe", headers, false,
                                         aw_on_frame, (void *)(uintptr_t)gen);
        if (!id) {
            if (!open_fails || open_fails % 6 == 0) {
                ESP_LOGW("DIAG", "subscribe open failed: the session is down or busy");
            }
            open_fails++;
            vTaskDelay(pdMS_TO_TICKS(AW_OPEN_RETRY_MS));
            continue;
        }
        open_fails = 0;
        ESP_LOGI("DIAG", "subscribe opening: POST /chat/subscribe");
        if (!noise_ctrl_req_send(id, "{}", 2, true, AW_SEND_WAIT_MS)) {
            ESP_LOGW("DIAG", "subscribe open failed: the body could not be sent");
            noise_ctrl_req_cancel(id);
            vTaskDelay(pdMS_TO_TICKS(AW_OPEN_RETRY_MS));
            continue;
        }
        while (!s_stream_done) {
            aw_busy_update();   /* lets the side-session window lapse */
            vTaskDelay(pdMS_TO_TICKS(250));
        }
        ESP_LOGI("DIAG", "subscribe reopening in %d s", AW_REOPEN_MS / 1000);
        vTaskDelay(pdMS_TO_TICKS(AW_REOPEN_MS));
    }
}

void approval_watch_start(void)
{
    static bool started;
    if (started) {
        return;
    }
    started = true;
    if (xTaskCreate(aw_task, "approval_watch", 4096, NULL, 4, NULL) != pdPASS) {
        ESP_LOGW("DIAG", "subscribe watch: the task could not be created");
        started = false;
    }
}

#endif  // CONFIG_HOMEHUB_DAEMON_REQUESTS
