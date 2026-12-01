/* ---- The streaming line scanner ---------------------------------------------
 * Session-task only (it runs inside the request callback). O(1) memory:
 * one level record per open container and the first AW_STR_CAP-1 bytes of
 * the string being read, which covers every key and value matched here. */

#define AW_MAX_DEPTH 12
#define AW_STR_CAP   24   /* "approvals.snapshot" is 18 */

enum { AW_KEY_OTHER, AW_KEY_EVENT, AW_KEY_TYPE, AW_KEY_PAYLOAD, AW_KEY_PENDING_APPR, AW_KEY_RECENT_APPR };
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

static void aw_line_done(aw_scan_t *s)
{
    if (s->have_event) {
        ESP_LOGI("DIAG", "event %s", s->event);
        if (!strcmp(s->event, "approvals.snapshot")) {
            if (s->saw_pending) {
                ESP_LOGI("DIAG", "approvals.snapshot pending=%u recent=%u", s->pending, s->recent);
            } else {
                ESP_LOGW("DIAG", "approvals.snapshot parse failed");
            }
            aw_struct_dump(s);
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

