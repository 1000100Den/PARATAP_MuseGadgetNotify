/*
 * Host reproduction of the approval_watch streaming scanner, updated for
 * diag9 (see build-log-stage-b.md). The scanner code is included verbatim
 * from sdk/esp32/main/approval_watch.c (the section between "The
 * streaming line scanner" and "The standing subscription", extracted to
 * aw_scanner_extract.inc); only the ESP log macros and strlcpy are
 * shimmed, and the log output is captured so the driver can classify
 * each input as COUNTS(pending,recent) / PARSE_FAILED / NO_REPORT.
 * The firmware source is not modified.
 *
 * The real snapshot shape (measured on hardware, diag8):
 *   {"event":"approvals.snapshot","payload":{"emitted_at_ms":N,
 *    "pending_approvals":[<approval>, ...],
 *    "recent_approvals":[<approval>, ...]}, ...}
 * with the whole line running to ~105 KB, almost all of it
 * recent_approvals history. There is no "approvals" key.
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- log capture shim ---- */
static int g_parse_failed;
static int g_have_counts;
static unsigned g_pending, g_recent;
static char g_event[64];

static void aw_log(int level, const char *fmt, ...)
{
    (void)level;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    unsigned p, r;
    if (strstr(buf, "approvals.snapshot parse failed")) {
        g_parse_failed = 1;
    } else if (sscanf(buf, "approvals.snapshot pending=%u recent=%u", &p, &r) == 2) {
        g_have_counts = 1;
        g_pending = p;
        g_recent = r;
    } else if (!strncmp(buf, "event ", 6)) {
        strncpy(g_event, buf + 6, sizeof(g_event) - 1);
        g_event[sizeof(g_event) - 1] = 0;
    }
}
#define ESP_LOGI(tag, ...) aw_log(0, __VA_ARGS__)
#define ESP_LOGW(tag, ...) aw_log(1, __VA_ARGS__)

/* ---- strlcpy shim ---- */
static size_t aw_strlcpy(char *dst, const char *src, size_t size)
{
    size_t n = strlen(src);
    if (size) {
        size_t take = n < size - 1 ? n : size - 1;
        memcpy(dst, src, take);
        dst[take] = 0;
    }
    return n;
}
#define strlcpy aw_strlcpy

/* ---- the scanner, verbatim ---- */
#include "aw_scanner_extract.inc"

/* ---- driver ---- */
enum { EXPECT_COUNTS, EXPECT_PARSE_FAILED, EXPECT_NO_REPORT };
static int g_failures;

static void run_case(const char *name, const char *json, int expect,
                     unsigned want_pending, unsigned want_recent)
{
    static const size_t chunks[] = {0, 1, 7, 1024};   /* 0 = whole */
    for (size_t ci = 0; ci < sizeof(chunks) / sizeof(chunks[0]); ci++) {
        aw_scan_t s;
        aw_scan_reset(&s);
        g_parse_failed = 0;
        g_have_counts = 0;
        g_pending = g_recent = 0;
        g_event[0] = 0;
        size_t len = strlen(json), off = 0, step = chunks[ci] ? chunks[ci] : len;
        while (off < len) {
            size_t n = len - off < step ? len - off : step;
            aw_scan_feed(&s, (const uint8_t *)json + off, n);
            off += n;
        }
        int ok;
        if (expect == EXPECT_COUNTS) {
            ok = g_have_counts && !g_parse_failed
                 && g_pending == want_pending && g_recent == want_recent;
        } else if (expect == EXPECT_PARSE_FAILED) {
            ok = g_parse_failed && !g_have_counts;
        } else {
            ok = !g_parse_failed && !g_have_counts;
        }
        if (!ok) {
            g_failures++;
            printf("MISMATCH %s (chunk=%zu): parse_failed=%d have_counts=%d pending=%u recent=%u event=%s\n",
                   name, chunks[ci], g_parse_failed, g_have_counts, g_pending, g_recent, g_event);
            return;
        }
    }
    printf("as-expected %s\n", name);
}

/* One approval element with the field set the real dump showed,
 * including nested objects and escapes/braces inside strings. */
static const char *ELEM_PENDING =
    "{\"always_scope\":\"session\",\"approval_id\":\"ap-0001\","
    "\"decided_at_ms\":0,\"decision\":\"\","
    "\"display\":{\"title\":\"run \\\"make\\\" {now}\",\"kind\":\"command\"},"
    "\"is_exclusive\":true,"
    "\"payload\":{\"argv\":[\"make\",\"-j4\"],\"cwd\":\"/tmp/x\"},"
    "\"process\":{\"pid\":421,\"name\":\"build\"},"
    "\"request_expires_at_ms\":1735000000000,\"requested_at_ms\":1734990000000,"
    "\"scope\":{\"chat\":\"main\"},\"status\":\"pending\"}";
static const char *ELEM_DECIDED =
    "{\"always_scope\":\"once\",\"approval_id\":\"ap-0002\","
    "\"decided_at_ms\":1734995000000,\"decision\":\"approved\","
    "\"display\":{\"title\":\"send mail\",\"kind\":\"tool\"},"
    "\"is_exclusive\":false,"
    "\"payload\":{\"to\":\"a@b.c\",\"body\":\"caf\\u00e9 [draft]\"},"
    "\"process\":{\"pid\":77,\"name\":\"mail\"},"
    "\"request_expires_at_ms\":1735000000000,\"requested_at_ms\":1734991000000,"
    "\"scope\":{\"chat\":\"main\"},\"status\":\"approved\"}";

int main(void)
{
    /* The real shape: pending 2, recent 3. */
    {
        char buf[8192];
        snprintf(buf, sizeof(buf),
                 "{\"event\":\"approvals.snapshot\",\"payload\":{\"emitted_at_ms\":1734999999999,"
                 "\"pending_approvals\":[%s,%s],\"recent_approvals\":[%s,%s,%s]},"
                 "\"seq\":1,\"type\":\"event\"}\n",
                 ELEM_PENDING, ELEM_PENDING, ELEM_DECIDED, ELEM_DECIDED, ELEM_DECIDED);
        run_case("real_basic", buf, EXPECT_COUNTS, 2, 3);
    }

    /* Key order permuted, recent first, extra sibling keys. */
    {
        char buf[8192];
        snprintf(buf, sizeof(buf),
                 "{\"type\":\"event\",\"seq\":9,\"event\":\"approvals.snapshot\",\"payload\":{"
                 "\"recent_approvals\":[%s],\"emitted_at_ms\":1,\"pending_approvals\":[%s],"
                 "\"extra\":{\"nested\":[1,2,3]}}}\n",
                 ELEM_DECIDED, ELEM_PENDING);
        run_case("real_permuted", buf, EXPECT_COUNTS, 1, 1);
    }

    /* Empty pending array is a valid snapshot: pending=0. */
    {
        char buf[8192];
        snprintf(buf, sizeof(buf),
                 "{\"event\":\"approvals.snapshot\",\"payload\":{\"emitted_at_ms\":1,"
                 "\"pending_approvals\":[],\"recent_approvals\":[%s]},\"seq\":1,\"type\":\"event\"}\n",
                 ELEM_DECIDED);
        run_case("real_empty_pending", buf, EXPECT_COUNTS, 0, 1);
    }

    /* Elements need not be objects: every value start at the array's
     * own depth counts, whatever its type. */
    run_case("mixed_elements",
             "{\"event\":\"approvals.snapshot\",\"payload\":{\"emitted_at_ms\":1,"
             "\"pending_approvals\":[\"x\",42,[1,2],{\"a\":1},null,true],"
             "\"recent_approvals\":[]},\"seq\":1,\"type\":\"event\"}\n",
             EXPECT_COUNTS, 6, 0);

    /* The pre-diag9 synthetic shape (payload.approvals) no longer
     * counts: the real format takes priority. */
    run_case("old_format_approvals",
             "{\"event\":\"approvals.snapshot\",\"payload\":{\"approvals\":["
             "{\"id\":\"a0\",\"status\":\"pending\"}]},\"seq\":1,\"type\":\"event\"}\n",
             EXPECT_PARSE_FAILED, 0, 0);

    /* No pending_approvals array at all: parse failure. */
    {
        char buf[8192];
        snprintf(buf, sizeof(buf),
                 "{\"event\":\"approvals.snapshot\",\"payload\":{\"emitted_at_ms\":1,"
                 "\"recent_approvals\":[%s]},\"seq\":1,\"type\":\"event\"}\n",
                 ELEM_DECIDED);
        run_case("missing_pending", buf, EXPECT_PARSE_FAILED, 0, 0);
    }

    /* pending_approvals present but not an array: parse failure. */
    run_case("pending_not_array",
             "{\"event\":\"approvals.snapshot\",\"payload\":{\"emitted_at_ms\":1,"
             "\"pending_approvals\":{\"count\":2},\"recent_approvals\":[]},"
             "\"seq\":1,\"type\":\"event\"}\n",
             EXPECT_PARSE_FAILED, 0, 0);

    /* A different event line produces no snapshot report. */
    run_case("other_event",
             "{\"event\":\"agent.status\",\"payload\":{\"state\":\"working\"},"
             "\"seq\":2,\"type\":\"event\"}\n",
             EXPECT_NO_REPORT, 0, 0);

    /* ~105 KB, like the real line: pending 2 and a long recent history
     * of fat elements (long strings with escapes and braces). */
    {
        size_t cap = 256 * 1024;
        char *big = malloc(cap);
        size_t n = (size_t)snprintf(big, cap,
                                    "{\"event\":\"approvals.snapshot\",\"payload\":{\"emitted_at_ms\":1734999999999,"
                                    "\"pending_approvals\":[");
        n += (size_t)snprintf(big + n, cap - n, "%s,%s],\"recent_approvals\":[",
                              ELEM_PENDING, ELEM_PENDING);
        for (int i = 0; i < 200; i++) {
            n += (size_t)snprintf(big + n, cap - n,
                                  "%s{\"approval_id\":\"ap-%04d\",\"status\":\"denied\","
                                  "\"decision\":\"denied\",\"decided_at_ms\":1734995000000,"
                                  "\"display\":{\"title\":\"step %d: \\\"run\\\" {x} [y] "
                                  "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                                  "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                                  "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                                  "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                                  "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"},"
                                  "\"payload\":{\"n\":%d},\"process\":{\"pid\":%d},"
                                  "\"requested_at_ms\":1734991000000,"
                                  "\"request_expires_at_ms\":1735000000000,"
                                  "\"scope\":{},\"is_exclusive\":false}",
                                  i ? "," : "", i, i, i, 1000 + i);
        }
        snprintf(big + n, cap - n, "]},\"seq\":1,\"type\":\"event\"}\n");
        printf("big line: %zu bytes\n", strlen(big));
        run_case("real_big_105k", big, EXPECT_COUNTS, 2, 200);
        free(big);
    }

    printf(g_failures ? "RESULT: %d mismatch(es)\n" : "RESULT: all cases behaved as expected\n",
           g_failures);
    return g_failures != 0;
}
