/* be_x11.c - X11 backend speaking the raw wire protocol (no Xlib/xcb).
 * Transport via lt_unix_connect / lt_tcp_connect from plat.h.
 *
 * Presenting
 *   - Requests are queued in an output buffer. Ordinary requests are written at once; image
 *     requests are batched and written when the frame ends (present_rects), when poll() runs
 *     (the app always polls right after presenting) or when the buffer passes XOUT_FLUSH.
 *   - MIT-SHM (local servers only: unix-socket connections, so never over ssh forwarding):
 *     the image lives in a SysV segment the server attached, and a ShmPutImage request of 40
 *     bytes replaces megabytes through the socket. Either the app draws straight into the
 *     segment (canvas_pixels hook, zero copy) or present copies the dirty rectangles into it
 *     (memcpy rows when the visual matches). The last ShmPutImage of a frame asks for a
 *     completion event (the server works in order, so it stands for the whole frame); the
 *     segment is only written again once it arrived, checked at the first present of the
 *     next frame (or in canvas_pixels): normally it is already there, so there is no round
 *     trip per frame. Each attach is verified once with a pattern read back through a pixmap
 *     (a container with its own IPC namespace may attach a different segment). Any MIT-SHM
 *     error, a refused or unverified attach (remote server, sandbox) or a missing extension
 *     falls back to PutImage; LT_X11_SHM=0 forces the fallback.
 *   - PutImage fallback: rows are copied with memcpy when the server's image format equals
 *     the canvas words (32 bpp, depth 24, same byte order), converted otherwise.
 *   - Expose: once a present covered the whole window, the last presented canvas is what the
 *     window shows, so Expose events are answered by the backend (repaint of the exposed
 *     box) instead of making the app redraw and re-send a full frame. Before that, and after
 *     every size change, LT_EV_EXPOSE is passed to the app as before.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include "gui.h"
#include "../plat/plat.h"

#define XQ_CAP 256
#define XPKT_MAX 4096
#define XOUT_FLUSH (1024UL * 1024UL)   /* write queued image requests beyond this many bytes */
#define XSHM_WAIT_MS 2000                /* longest wait for a ShmPutImage completion */

typedef struct x11 {
    lt_stream *s;
    int msb;                 /* our byte order: 1 = MSB first */
    int img_msb;             /* server image byte order */
    lt_u32 base, mask, inc, nextn;
    int maxreq;              /* in 4-byte units */
    lt_u32 root, rootvis;
    int depth, bpp, spad;
    lt_u32 win, gc;
    int w, h;
    int seq;
    lt_u32 a_prot, a_del, a_netname, a_utf8;
    lt_u32 a_wmstate, a_maxh, a_maxv, a_fs;
    lt_u32 a_icon;           /* _NET_WM_ICON */
    int fullscreen;
    int root_w, root_h;
    double xft_dpi;          /* from RESOURCE_MANAGER, 0 = none */
    double xs_dpi;           /* XSETTINGS Xft/DPI, 0 = none */
    int xs_wscale;           /* XSETTINGS Gdk/WindowScalingFactor, 0 = none */
    int mm_w;                /* root screen width in millimetres (0 = unknown) */
    int scale_logged;        /* LT_SCALE_DEBUG report already printed */
    int n_mon;               /* RandR monitors (connected outputs with a CRTC) */
    struct { int x, y, w, h, mm_w, mm_h, primary; } mon[8];
    int minw, minh;          /* WM_NORMAL_HINTS minimum, 0 = none */
    int init_x, init_y, init_flags;
    int min_kc, kpk, nkc;
    lt_u32 *syms;
    lt_u8 *in;
    size_t in_len, in_cap;
    lt_event q[XQ_CAP];
    int q_head, q_count;
    int dead;
    int waiting, want_seq, got_reply, got_err;
    lt_u8 *reply;
    size_t reply_len;
    lt_buf out;              /* requests not written yet */
    int local;               /* unix-domain connection: the server shares our SysV IPC */
    int native;              /* image bytes == canvas words (32 bpp, depth 24, our byte order) */
    /* MIT-SHM */
    int shm_state;           /* 1 usable, 0 not probed, -1 unavailable / failed */
    int shm_major, shm_event;
    int shm_err;             /* an error for a MIT-SHM request arrived */
    lt_shm *seg;             /* segment the server attached (seg_xid) */
    lt_u32 seg_xid;
    int seg_attached;
    int shm_busy;            /* ShmPutImage completions still outstanding */
    int in_frame;            /* the segment was written since the last poll() */
    /* Expose handled in the backend */
    lt_canvas *last;         /* canvas of the last present */
    int img_valid;           /* `last` holds everything the window shows */
    int exp_pending, exp_ready;
    lt_rect exp_box;
} x11;

static void shm_release(x11 *x);
static void expose_repaint(x11 *x);
static void conv_rows(const x11 *x, const lt_canvas *c, lt_rect r, lt_u8 *img, size_t stride,
                      int img_x, int img_y);

/* ------------------------------------------------------------------ */
/* encoding                                                            */
static void p8(lt_buf *b, int v) { lt_buf_putc(b, v & 0xFF); }
static void p16(const x11 *x, lt_buf *b, lt_u32 v) {
    lt_u8 t[2];
    if (x->msb) lt_wr_be(t, 2, v); else lt_wr_le(t, 2, v);
    lt_buf_append(b, t, 2);
}
static void p32(const x11 *x, lt_buf *b, lt_u32 v) {
    lt_u8 t[4];
    if (x->msb) lt_wr_be(t, 4, v); else lt_wr_le(t, 4, v);
    lt_buf_append(b, t, 4);
}
static lt_u32 r16(const x11 *x, const lt_u8 *p) { return x->msb ? lt_rd_be(p, 2) : lt_rd_le(p, 2); }
static lt_u32 r32(const x11 *x, const lt_u8 *p) { return x->msb ? lt_rd_be(p, 4) : lt_rd_le(p, 4); }
static int r16s(const x11 *x, const lt_u8 *p) {
    lt_u32 v = r16(x, p);
    return (int)(v & 0x8000UL ? (long)v - 65536L : (long)v);
}
static void pad4(lt_buf *b) { while (b->len & 3) lt_buf_putc(b, 0); }

static void req_begin(lt_buf *b, int op, int b1) {
    lt_buf_clear(b);
    p8(b, op); p8(b, b1); p8(b, 0); p8(b, 0);
}
/* write every queued request; 0 ok */
static int xflush(x11 *x) {
    size_t off = 0;
    if (x->out.len == 0) return x->dead ? -1 : 0;
    if (x->dead) { lt_buf_clear(&x->out); return -1; }
    while (off < x->out.len) {          /* lt_stream_write takes an int count */
        size_t n = x->out.len - off;
        if (n > 0x40000000UL) n = 0x40000000UL;
        if (lt_stream_write(x->s, x->out.data + off, (int)n) < 0) { x->dead = 1; break; }
        off += n;
    }
    lt_buf_clear(&x->out);
    return x->dead ? -1 : 0;
}

/* store the length (in 4-byte words) of the request starting at byte `at` of buf */
static int set_len(const x11 *x, lt_buf *b, size_t at) {
    lt_u8 t[2];
    size_t words;
    pad4(b);
    words = (b->len - at) / 4;
    if (words > 65535UL) return -1;
    if (x->msb) lt_wr_be(t, 2, (lt_u32)words); else lt_wr_le(t, 2, (lt_u32)words);
    b->data[at + 2] = (char)t[0]; b->data[at + 3] = (char)t[1];
    return 0;
}

/* finish (pad, fill length) and send at once (after anything queued). returns 0 ok */
static int req_end(x11 *x, lt_buf *b) {
    if (x->dead || set_len(x, b, 0) < 0) return -1;
    lt_buf_append(&x->out, b->data, b->len);
    x->seq = (x->seq + 1) & 0xFFFF;
    return xflush(x);
}

/* queued requests built straight in the output buffer (image data, no extra copy) */
static size_t out_begin(x11 *x, int op, int b1) {
    size_t at = x->out.len;
    p8(&x->out, op); p8(&x->out, b1); p8(&x->out, 0); p8(&x->out, 0);
    return at;
}
static int out_end(x11 *x, size_t at) {
    if (set_len(x, &x->out, at) < 0) { x->out.len = at; return -1; }
    x->seq = (x->seq + 1) & 0xFFFF;
    if (x->out.len >= XOUT_FLUSH) return xflush(x);
    return x->dead ? -1 : 0;
}

/* ------------------------------------------------------------------ */
/* events                                                              */
static void q_push(x11 *x, const lt_event *ev) {
    int i;
    if (x->q_count >= XQ_CAP) return;
    i = (x->q_head + x->q_count) % XQ_CAP;
    x->q[i] = *ev;
    x->q_count++;
}
static void q_simple(x11 *x, lt_ev_type t) {
    lt_event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = t;
    q_push(x, &ev);
}

static int key_of(lt_u32 s) {
    if (s >= 0x20 && s <= 0x7e) return (s >= 'A' && s <= 'Z') ? (int)s + 32 : (int)s;
    if (s >= 0xffb0 && s <= 0xffb9) return (int)('0' + (s - 0xffb0));
    if (s >= 0xffbe && s <= 0xffc9) return LT_KEY_F1 + (int)(s - 0xffbe);
    switch (s) {
    case 0xff08: return LT_KEY_BACKSPACE;
    case 0xff09: return LT_KEY_TAB;
    case 0xff0d: case 0xff8d: return LT_KEY_ENTER;
    case 0xff1b: return LT_KEY_ESCAPE;
    case 0xffff: case 0xff9f: return LT_KEY_DELETE;
    case 0xff50: case 0xff95: return LT_KEY_HOME;
    case 0xff51: case 0xff96: return LT_KEY_LEFT;
    case 0xff52: case 0xff97: return LT_KEY_UP;
    case 0xff53: case 0xff98: return LT_KEY_RIGHT;
    case 0xff54: case 0xff99: return LT_KEY_DOWN;
    case 0xff55: case 0xff9a: return LT_KEY_PAGEUP;
    case 0xff56: case 0xff9b: return LT_KEY_PAGEDOWN;
    case 0xff57: case 0xff9c: return LT_KEY_END;
    case 0xff63: case 0xff9e: return LT_KEY_INSERT;
    case 0xffab: return '+';
    case 0xffad: return '-';
    case 0xffaa: return '*';
    case 0xffaf: return '/';
    case 0xffae: return '.';
    case 0xffbd: return '=';
    default: break;
    }
    return 0;
}

/* code point typed by a keysym, or 0 */
static lt_u32 sym_text(lt_u32 s) {
    if (s >= 0x20 && s <= 0x7e) return s;
    if (s >= 0xa0 && s <= 0xff) return s;
    if (s >= 0x1000100UL && s <= 0x110ffffUL) return s - (lt_u32)0x1000000UL;
    if (s >= 0xffb0 && s <= 0xffb9) return '0' + (s - 0xffb0);
    switch (s) {
    case 0xffab: return '+';
    case 0xffad: return '-';
    case 0xffaa: return '*';
    case 0xffaf: return '/';
    case 0xffae: return '.';
    case 0xffbd: return '=';
    default: break;
    }
    return 0;
}

static int utf8_put(char *d, lt_u32 c) {
    if (c < 0x80) { d[0] = (char)c; return 1; }
    if (c < 0x800) { d[0] = (char)(0xC0 | (c >> 6)); d[1] = (char)(0x80 | (c & 0x3F)); return 2; }
    if (c < 0x10000UL) {
        d[0] = (char)(0xE0 | (c >> 12)); d[1] = (char)(0x80 | ((c >> 6) & 0x3F));
        d[2] = (char)(0x80 | (c & 0x3F)); return 3;
    }
    d[0] = (char)(0xF0 | (c >> 18)); d[1] = (char)(0x80 | ((c >> 12) & 0x3F));
    d[2] = (char)(0x80 | ((c >> 6) & 0x3F)); d[3] = (char)(0x80 | (c & 0x3F));
    return 4;
}

static int conv_mods(int state) {
    int m = 0;
    if (state & 1) m |= LT_MOD_SHIFT;
    if (state & 4) m |= LT_MOD_CTRL;
    if (state & 8) m |= LT_MOD_ALT;
    if (state & 0x40) m |= LT_MOD_SUPER;
    return m;
}

static void handle_key(x11 *x, int down, int kc, int state) {
    lt_event ev;
    lt_u32 s0 = 0, s1 = 0, sym;
    int idx = kc - x->min_kc, shift, lock, numlock;
    int key;
    if (!x->syms || idx < 0 || idx >= x->nkc) return;
    s0 = x->syms[idx * x->kpk];
    if (x->kpk > 1) s1 = x->syms[idx * x->kpk + 1];
    shift = (state & 1) != 0;
    lock = (state & 2) != 0;
    numlock = (state & 0x10) != 0;
    sym = s0;
    if (s0 >= 0xff80 && s0 <= 0xffbd) {
        if ((shift != 0) != (numlock != 0) && s1) sym = s1;
    } else if (shift) {
        if (s1) sym = s1;
    } else if (lock && s0 >= 'a' && s0 <= 'z' && s1) {
        sym = s1;
    }
    if (s0 >= 0xff80 && s0 <= 0xffbd) key = key_of(sym);
    else {
        key = key_of(s0);
        if (!key) key = key_of(sym);
    }
    if (!key && !sym_text(sym)) return;
    memset(&ev, 0, sizeof ev);
    ev.type = down ? LT_EV_KEY_DOWN : LT_EV_KEY_UP;
    ev.key = key;
    ev.mods = conv_mods(state);
    if (key) q_push(x, &ev);
    if (down && !(state & (4 | 8))) {
        lt_u32 cp = sym_text(sym);
        if (cp) {
            int n;
            memset(&ev, 0, sizeof ev);
            ev.type = LT_EV_TEXT;
            ev.mods = conv_mods(state);
            n = utf8_put(ev.text, cp);
            ev.text[n] = '\0';
            q_push(x, &ev);
        }
    }
}

static void handle_event(x11 *x, const lt_u8 *p) {
    int type = p[0] & 0x7F;
    lt_event ev;
    memset(&ev, 0, sizeof ev);
    if (x->shm_major != 0 && type == x->shm_event) {     /* ShmCompletion */
        if (x->shm_busy > 0) x->shm_busy--;
        return;
    }
    switch (type) {
    case 2: case 3:
        handle_key(x, type == 2, p[1], (int)r16(x, p + 28));
        break;
    case 4: case 5: {
        int d = p[1];
        ev.x = r16s(x, p + 24); ev.y = r16s(x, p + 26);
        ev.mods = conv_mods((int)r16(x, p + 28));
        if (d >= 1 && d <= 3) {
            ev.type = (type == 4) ? LT_EV_MOUSE_DOWN : LT_EV_MOUSE_UP;
            ev.button = d;
            q_push(x, &ev);
        } else if (type == 4 && (d == 4 || d == 5)) {
            ev.type = LT_EV_WHEEL; ev.wheel = (d == 4) ? 1 : -1;
            q_push(x, &ev);
        } else if (type == 4 && (d == 6 || d == 7)) {
            ev.type = LT_EV_WHEEL; ev.wheel = 0; ev.button = (d == 6) ? -1 : 1;
            q_push(x, &ev);
        }
        break;
    }
    case 6:
        ev.type = LT_EV_MOUSE_MOVE;
        ev.x = r16s(x, p + 24); ev.y = r16s(x, p + 26);
        ev.mods = conv_mods((int)r16(x, p + 28));
        if (x->q_count > 0) { /* coalesce motion floods so QUIT/EXPOSE are never dropped */
            lt_event *last = &x->q[(x->q_head + x->q_count - 1) % XQ_CAP];
            if (last->type == LT_EV_MOUSE_MOVE) { *last = ev; break; }
        }
        q_push(x, &ev);
        break;
    case 10:
        if (p[8] == 0) q_simple(x, LT_EV_FOCUS_LOST);
        break;
    case 12: {
        /* answered here (repaint from the last presented canvas, see x_poll) once that canvas
         * holds the whole window; otherwise the app redraws */
        lt_rect r = lt_rect_make((int)r16(x, p + 8), (int)r16(x, p + 10), (int)r16(x, p + 12),
                                 (int)r16(x, p + 14));
        int last_of_series = r16(x, p + 16) == 0;
        if (x->img_valid) {
            if (x->exp_pending) {
                int x0 = LT_MIN(x->exp_box.x, r.x), y0 = LT_MIN(x->exp_box.y, r.y);
                int x1 = LT_MAX(x->exp_box.x + x->exp_box.w, r.x + r.w);
                int y1 = LT_MAX(x->exp_box.y + x->exp_box.h, r.y + r.h);
                r = lt_rect_make(x0, y0, x1 - x0, y1 - y0);
            }
            x->exp_box = r;
            x->exp_pending = 1;
            if (last_of_series) x->exp_ready = 1;
        } else if (last_of_series) {
            x->exp_pending = x->exp_ready = 0;
            q_simple(x, LT_EV_EXPOSE);
        }
        break;
    }
    case 22: {
        int w = (int)r16(x, p + 20), h = (int)r16(x, p + 22);
        if (w > 0 && h > 0 && (w != x->w || h != x->h)) {
            x->w = w; x->h = h;
            /* the app redraws everything at the new size; until a full present the backend
             * has no complete copy of the window */
            x->img_valid = 0;
            x->exp_pending = x->exp_ready = 0;
            ev.type = LT_EV_RESIZE; ev.x = w; ev.y = h;
            if (x->q_count > 0) {
                lt_event *last = &x->q[(x->q_head + x->q_count - 1) % XQ_CAP];
                if (last->type == LT_EV_RESIZE) { *last = ev; break; }
            }
            q_push(x, &ev);
        }
        break;
    }
    case 33:
        if (p[1] == 32 && r32(x, p + 8) == x->a_prot && r32(x, p + 12) == x->a_del)
            q_simple(x, LT_EV_QUIT);
        break;
    default:
        break;
    }
}

/* consume one complete packet from the input buffer; returns 1 if consumed */
static int process_packet(x11 *x) {
    size_t total;
    lt_u8 *p = x->in;
    int type;
    if (x->in_len < 32) return 0;
    type = p[0] & 0x7F;
    total = 32;
    if (p[0] == 1 || type == 35) total += 4 * (size_t)r32(x, p + 4);
    if (total > 4UL * 1024UL * 1024UL) { /* absurd length: protocol desync */
        fprintf(stderr, "x11: oversized packet, closing\n");
        x->dead = 1;
        x->in_len = 0;
        return 0;
    }
    if (x->in_len < total) return 0;
    if (p[0] == 0) {
        if (x->shm_major != 0 && p[10] == x->shm_major) {
            x->shm_err = 1;              /* MIT-SHM refused (remote server, limits): fall back */
            if (getenv("LT_X11_DEBUG") != NULL)
                fprintf(stderr, "x11: MIT-SHM error code %d minor %d\n", p[1], (int)r16(x, p + 8));
        } else {
            fprintf(stderr, "x11: error code %d major %d minor %d seq %u value 0x%lx\n",
                    p[1], p[10], (int)r16(x, p + 8), (unsigned)r16(x, p + 2),
                    (unsigned long)r32(x, p + 4));
        }
        if (x->waiting && (int)r16(x, p + 2) == x->want_seq) x->got_err = 1;
    } else if (p[0] == 1) {
        if (x->waiting && (int)r16(x, p + 2) == x->want_seq && !x->got_reply) {
            x->reply = (lt_u8 *)lt_malloc(total);
            memcpy(x->reply, p, total);
            x->reply_len = total;
            x->got_reply = 1;
        }
    } else {
        handle_event(x, p);
    }
    memmove(x->in, x->in + total, x->in_len - total);
    x->in_len -= total;
    return 1;
}

/* read more bytes; returns >0 got data, 0 timeout, -1 closed */
static int fill(x11 *x, int timeout_ms) {
    int n;
    if (x->in_cap - x->in_len < XPKT_MAX) {
        x->in_cap = x->in_len + XPKT_MAX * 2;
        x->in = (lt_u8 *)lt_realloc(x->in, x->in_cap);
    }
    n = lt_stream_read(x->s, x->in + x->in_len, XPKT_MAX, timeout_ms);
    if (n < 0) { x->dead = 1; return -1; }
    x->in_len += (size_t)n;
    return n;
}

/* wait for the reply of request number `seq` (the seq it was sent with) */
static int wait_reply(x11 *x, int seq, int timeout_ms) {
    double end = lt_plat_now_ms() + timeout_ms;
    if (xflush(x) < 0) return -1;
    x->waiting = 1; x->want_seq = seq & 0xFFFF; x->got_reply = 0; x->got_err = 0;
    while (!x->got_reply && !x->got_err) {
        double left;
        if (process_packet(x)) continue;
        left = end - lt_plat_now_ms();
        if (left <= 0 || x->dead) break;
        if (fill(x, (int)left + 1) < 0) break;
    }
    x->waiting = 0;
    return x->got_reply ? 0 : -1;
}

static void drop_reply(x11 *x) {
    if (x->reply) lt_free(x->reply);
    x->reply = NULL; x->reply_len = 0;
}

static lt_u32 alloc_id(x11 *x) {
    lt_u32 id = x->base + x->nextn * x->inc;
    x->nextn++;
    return id;
}

/* ------------------------------------------------------------------ */
/* setup                                                               */
static int parse_display(const char *d, char *host, size_t hcap, int *num, char *path,
                         size_t pcap) {
    const char *colon;
    const char *p;
    host[0] = '\0'; path[0] = '\0';
    if (d[0] == '/') { /* full socket path (e.g. XQuartz); number after last ':' */
        lt_strlcpy(path, d, pcap);
        colon = strrchr(d, ':');
        *num = colon ? atoi(colon + 1) : 0;
        return 0;
    }
    colon = strrchr(d, ':');
    if (!colon) return -1;
    if ((size_t)(colon - d) >= hcap) return -1;
    memcpy(host, d, (size_t)(colon - d));
    host[colon - d] = '\0';
    p = colon + 1;
    if (*p == ':') p++; /* DECnet-style "::" ignored */
    if (!isdigit((unsigned char)*p)) return -1;
    *num = atoi(p);
    if (strcmp(host, "unix") == 0) host[0] = '\0';
    return 0;
}

static char *read_hostname(void) {
    const char *files[2];
    int i;
    char *e;
    files[0] = "/proc/sys/kernel/hostname";
    files[1] = "/etc/hostname";
    for (i = 0; i < 2; i++) {
        size_t n;
        char *s = lt_file_read(files[i], &n);
        if (s) { lt_str_trim(s); if (s[0]) return s; lt_free(s); }
    }
    e = getenv("HOSTNAME");
    if (!e) e = getenv("HOST");
    return e ? lt_strdup(e) : NULL;
}

/* find a MIT-MAGIC-COOKIE-1 for display num; returns malloc'd 16+ byte cookie or NULL */
static lt_u8 *find_cookie(const char *host, int num, size_t *clen) {
    char *path = NULL, *env, *data = NULL, *myhost;
    size_t len = 0, pos = 0;
    char numstr[16];
    lt_u8 *best = NULL;
    size_t bestlen = 0;
    int bestscore = 0;
    *clen = 0;
    env = getenv("XAUTHORITY");
    if (env && env[0]) path = lt_strdup(env);
    else {
        char *home = getenv("HOME");
        if (!home) return NULL;
        path = lt_path_join(home, ".Xauthority");
    }
    data = lt_file_read(path, &len);
    lt_free(path);
    if (!data) return NULL;
    myhost = read_hostname();
    lt_snprintf(numstr, sizeof numstr, "%d", num);
    while (pos + 2 <= len) {
        const lt_u8 *u = (const lt_u8 *)data;
        lt_u32 fam, al, nl, kl, dl;
        const lt_u8 *addr, *number, *name, *dat;
        int score = 0;
        fam = lt_rd_be(u + pos, 2); pos += 2;
        if (pos + 2 > len) break;
        al = lt_rd_be(u + pos, 2); pos += 2; addr = u + pos; pos += al;
        if (pos + 2 > len) break;
        nl = lt_rd_be(u + pos, 2); pos += 2; number = u + pos; pos += nl;
        if (pos + 2 > len) break;
        kl = lt_rd_be(u + pos, 2); pos += 2; name = u + pos; pos += kl;
        if (pos + 2 > len) break;
        dl = lt_rd_be(u + pos, 2); pos += 2; dat = u + pos; pos += dl;
        if (pos > len) break;
        if (kl != 18 || memcmp(name, "MIT-MAGIC-COOKIE-1", 18) != 0) continue;
        if (nl != 0 && !(nl == strlen(numstr) && memcmp(number, numstr, nl) == 0)) continue;
        if (fam == 65535UL) score = 3;
        else if (fam == 256) {
            const char *want = host[0] ? host : myhost;
            if (want && strlen(want) == al && memcmp(addr, want, al) == 0) score = 4;
            else score = 1;
        } else score = 1;
        if (score > bestscore) {
            bestscore = score;
            if (best) lt_free(best);
            best = (lt_u8 *)lt_malloc(dl ? dl : 1);
            memcpy(best, dat, dl);
            bestlen = dl;
        }
    }
    if (myhost) lt_free(myhost);
    lt_free(data);
    *clen = bestlen;
    return best;
}

static int do_setup(x11 *x, const char *host, int num) {
    lt_buf b;
    lt_u8 hdr[8];
    lt_u8 *d;
    size_t total, off, i, vlen;
    int nformats, nroots, j, k, found_fmt;
    lt_u8 *cookie;
    size_t clen = 0;
    lt_u32 vis_masks[3];
    lt_u32 want_vis;
    const char *an = "MIT-MAGIC-COOKIE-1";
    int status;

    cookie = find_cookie(host, num, &clen);
    lt_buf_init(&b);
    {
        lt_u32 one = 1;
        x->msb = (*(const lt_u8 *)&one == 0);
    }
    p8(&b, x->msb ? 'B' : 'l'); p8(&b, 0);
    p16(x, &b, 11); p16(x, &b, 0);
    if (cookie && clen) {
        p16(x, &b, 18); p16(x, &b, (lt_u32)clen); p16(x, &b, 0);
        lt_buf_append(&b, an, 18); pad4(&b);
        lt_buf_append(&b, cookie, clen); pad4(&b);
    } else {
        p16(x, &b, 0); p16(x, &b, 0); p16(x, &b, 0);
    }
    if (cookie) lt_free(cookie);
    status = lt_stream_write(x->s, b.data, (int)b.len);
    lt_buf_free(&b);
    if (status < 0) return -1;
    if (lt_stream_read_full(x->s, hdr, 8, 5000) != 8) return -1;
    total = 8 + 4 * (size_t)r16(x, hdr + 6);
    if (hdr[0] != 1) {
        d = (lt_u8 *)lt_calloc(1, total + 1);
        memcpy(d, hdr, 8);
        if ((size_t)hdr[1] > total - 8) hdr[1] = (lt_u8)(total - 8);
        if (total > 8) lt_stream_read_full(x->s, d + 8, (int)(total - 8), 2000);
        d[total] = 0;
        fprintf(stderr, "x11: connection refused: %.*s\n", (int)hdr[1], (char *)d + 8);
        lt_free(d);
        return -1;
    }
    d = (lt_u8 *)lt_malloc(total + 8);
    memcpy(d, hdr, 8);
    if (total > 8 && lt_stream_read_full(x->s, d + 8, (int)(total - 8), 5000) != (int)(total - 8)) {
        lt_free(d);
        return -1;
    }
    if (total < 48) { lt_free(d); return -1; }
    x->base = r32(x, d + 12);
    x->mask = r32(x, d + 16);
    x->maxreq = (int)r16(x, d + 26);
    if (x->maxreq < 16) x->maxreq = 4096;
    nroots = d[28]; nformats = d[29];
    x->img_msb = d[30] != 0;
    x->min_kc = d[34];
    vlen = r16(x, d + 24);
    if (x->mask == 0) { lt_free(d); return -1; }
    x->inc = x->mask & (~x->mask + 1);
    off = 40 + ((vlen + 3) & ~(size_t)3);
    if (off + 8 * (size_t)nformats > total) { lt_free(d); return -1; }
    {
        size_t fo = off;
        off += 8 * (size_t)nformats;
        if (nroots < 1 || off + 40 > total) { lt_free(d); return -1; }
        x->root = r32(x, d + off);
        x->rootvis = r32(x, d + off + 32);
        x->depth = d[off + 38];
        x->w = (int)r16(x, d + off + 20);
        x->h = (int)r16(x, d + off + 22);
        x->root_w = x->w; x->root_h = x->h;
        x->mm_w = (int)r16(x, d + off + 24);
        found_fmt = 0;
        for (i = 0; i < (size_t)nformats; i++) {
            if (d[fo + 8 * i] == x->depth) {
                x->bpp = d[fo + 8 * i + 1];
                x->spad = d[fo + 8 * i + 2];
                found_fmt = 1;
            }
        }
    }
    if (!found_fmt) { lt_free(d); return -1; }
    /* locate the root visual */
    want_vis = x->rootvis;
    vis_masks[0] = vis_masks[1] = vis_masks[2] = 0;
    {
        int ndepths = d[off + 39], vclass = -1;
        size_t o = off + 40;
        for (j = 0; j < ndepths && o + 8 <= total; j++) {
            int nv = (int)r16(x, d + o + 2);
            o += 8;
            for (k = 0; k < nv && o + 24 <= total; k++, o += 24) {
                if (r32(x, d + o) == want_vis) {
                    vclass = d[o + 4];
                    vis_masks[0] = r32(x, d + o + 8);
                    vis_masks[1] = r32(x, d + o + 12);
                    vis_masks[2] = r32(x, d + o + 16);
                }
            }
        }
        lt_free(d);
        if (vclass != 4) {
            fprintf(stderr, "x11: root visual is not TrueColor\n");
            return -1;
        }
    }
    if (x->bpp == 32 && (x->depth == 24 || x->depth == 32) && vis_masks[0] == 0xFF0000UL &&
        vis_masks[1] == 0xFF00UL && vis_masks[2] == 0xFFUL)
        return 0;
    if (x->bpp == 16 && x->depth == 16 && vis_masks[0] == 0xF800UL && vis_masks[1] == 0x7E0UL &&
        vis_masks[2] == 0x1FUL)
        return 0;
    fprintf(stderr, "x11: unsupported pixel format (depth %d bpp %d)\n", x->depth, x->bpp);
    return -1;
}

static lt_u32 intern_send(x11 *x, lt_buf *b, const char *name, int *seq) {
    size_t n = strlen(name);
    req_begin(b, 16, 0);
    p16(x, b, (lt_u32)n); p16(x, b, 0);
    lt_buf_append(b, name, n);
    req_end(x, b);
    *seq = x->seq;
    return 0;
}

static int fetch_keymap(x11 *x, lt_buf *b) {
    int seq, count, i;
    x->min_kc = x->min_kc ? x->min_kc : 8;
    count = 256 - x->min_kc;
    req_begin(b, 101, 0);
    p8(b, x->min_kc); p8(b, count); p16(x, b, 0);
    if (req_end(x, b) < 0) return -1;
    seq = x->seq;
    if (wait_reply(x, seq, 5000) < 0) { drop_reply(x); return -1; }
    x->kpk = x->reply[1];
    if (x->kpk > 0) {
        size_t words = (size_t)r32(x, x->reply + 4);
        x->nkc = (int)(words / (size_t)x->kpk);
        if (x->nkc > count) x->nkc = count;
        x->syms = (lt_u32 *)lt_malloc(sizeof(lt_u32) * (size_t)x->nkc * (size_t)x->kpk + 4);
        for (i = 0; i < x->nkc * x->kpk; i++) x->syms[i] = r32(x, x->reply + 32 + 4 * i);
    }
    drop_reply(x);
    return 0;
}

static void x_free(x11 *x) {
    if (!x) return;
    if (x->seg) lt_shm_destroy(x->seg);
    lt_buf_free(&x->out);
    if (x->s) lt_stream_close(x->s);
    if (x->syms) lt_free(x->syms);
    if (x->in) lt_free(x->in);
    if (x->reply) lt_free(x->reply);
    lt_free(x);
}

/* ------------------------------------------------------------------ */
/* backend methods                                                     */
static void change_prop(x11 *x, lt_buf *b, lt_u32 prop, lt_u32 type, int fmt, const void *data,
                        size_t units) {
    size_t bytes = units * (size_t)(fmt / 8);
    req_begin(b, 18, 0);
    p32(x, b, x->win); p32(x, b, prop); p32(x, b, type);
    p8(b, fmt); p8(b, 0); p8(b, 0); p8(b, 0);
    p32(x, b, (lt_u32)units);
    lt_buf_append(b, data, bytes);
    req_end(x, b);
}

/* _NET_WM_ICON: CARDINAL[] of width, height, then width*height ARGB pixels (straight alpha,
 * row-major) per image. On the wire each CARDINAL of a format-32 property is 4 bytes in the
 * client's byte order (Xlib's XChangeProperty wants a C long per item instead, 8 bytes on LP64;
 * this backend speaks the protocol itself, so that rule does not apply here). All sizes come to
 * ~90 000 words, more than one request may carry: the first chunk replaces the property, the
 * rest are appended (mode 2), each within the server's maximum request length. */
static const int x_icon_sizes[7] = { 16, 24, 32, 48, 64, 128, 256 };

static void x_set_icon(lt_backend *be, lt_appicon_fn render) {
    x11 *x = (x11 *)be->impl;
    lt_buf data, b;
    lt_u32 *px;
    size_t words, off, chunk;
    int k, i, n;
    if (!x || !x->win || x->dead || !x->a_icon || !render) return;
    px = (lt_u32 *)lt_malloc(sizeof(lt_u32) * 256U * 256U);
    lt_buf_init(&data);
    for (k = 0; k < 7; k++) {
        n = x_icon_sizes[k];
        memset(px, 0, sizeof(lt_u32) * (size_t)n * (size_t)n);
        render(px, n);
        p32(x, &data, (lt_u32)n);
        p32(x, &data, (lt_u32)n);
        for (i = 0; i < n * n; i++) p32(x, &data, px[i]);
    }
    lt_free(px);
    words = data.len / 4;
    /* ChangeProperty is 6 words before the data */
    chunk = x->maxreq > 1030 ? (size_t)x->maxreq - 6U : 1024U;
    if (chunk > 16384U) chunk = 16384U;
    lt_buf_init(&b);
    for (off = 0; off < words && !x->dead; off += chunk) {
        size_t m = words - off < chunk ? words - off : chunk;
        req_begin(&b, 18, off == 0 ? 0 : 2);
        p32(x, &b, x->win); p32(x, &b, x->a_icon); p32(x, &b, 6);   /* CARDINAL */
        p8(&b, 32); p8(&b, 0); p8(&b, 0); p8(&b, 0);
        p32(x, &b, (lt_u32)m);
        lt_buf_append(&b, data.data + off * 4U, m * 4U);
        if (req_end(x, &b) < 0) break;
    }
    lt_buf_free(&b);
    lt_buf_free(&data);
}

static void set_title_impl(lt_backend *be, const char *title) {
    x11 *x = (x11 *)be->impl;
    lt_buf b;
    size_t n;
    if (!x || !x->win || !title) return;
    n = strlen(title);
    if (n > 1024) n = 1024;
    lt_buf_init(&b);
    change_prop(x, &b, 39, 31, 8, title, n);
    if (x->a_netname && x->a_utf8) change_prop(x, &b, x->a_netname, x->a_utf8, 8, title, n);
    lt_buf_free(&b);
}


/* ---- display scale, geometry ---- */
/* "Xft.dpi: 144" -> 144.0; 0.0 when absent or out of range */
double lt_x11_parse_xft_dpi(const char *res) {
    const char *p = res;
    static const char key[] = "xft.dpi:";
    if (!res) return 0.0;
    while (*p) {
        const char *q = p;
        size_t i = 0;
        while (key[i] && q[i] && tolower((unsigned char)q[i]) == key[i]) i++;
        if (key[i] == '\0') {
            double v;
            q += i;
            while (*q == ' ' || *q == '\t') q++;
            v = atof(q);
            return (v >= 24.0 && v <= 1000.0) ? v : 0.0;
        }
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    return 0.0;
}

/* XSETTINGS blob (_XSETTINGS_SETTINGS on the _XSETTINGS_S0 owner; GNOME, Cinnamon,
 * MATE, XFCE): extracts Xft/DPI (dpi * 1024) and Gdk/WindowScalingFactor. Returns 0 when
 * the blob parsed, -1 when malformed; outputs are left untouched when a key is absent. */
int lt_x11_parse_xsettings(const unsigned char *d, size_t n, double *dpi, int *wscale) {
    size_t off = 12, i, cnt, nlen;
    int msb;
    if (d == NULL || n < 12) return -1;
    msb = d[0] != 0;
    cnt = (size_t)(msb ? lt_rd_be(d + 8, 4) : lt_rd_le(d + 8, 4));
    for (i = 0; i < cnt; i++) {
        int type;
        const unsigned char *name;
        if (off + 4 > n) return -1;
        type = d[off];
        nlen = (size_t)(msb ? lt_rd_be(d + off + 2, 2) : lt_rd_le(d + off + 2, 2));
        name = d + off + 4;
        off += 4 + ((nlen + 3) & ~(size_t)3) + 4;      /* name, padding, serial */
        if (off > n) return -1;
        if (type == 0) {                                 /* integer */
            long v;
            if (off + 4 > n) return -1;
            v = (long)(msb ? lt_rd_be(d + off, 4) : lt_rd_le(d + off, 4));
            if (v > 0x7FFFFFFFL) v = -1;
            if (nlen == 7 && memcmp(name, "Xft/DPI", 7) == 0 && v > 0) {
                double dv = (double)v / 1024.0;
                if (dv >= 24.0 && dv <= 1000.0) *dpi = dv;
            } else if (nlen == 23 && memcmp(name, "Gdk/WindowScalingFactor", 23) == 0 &&
                       v >= 1 && v <= 8) {
                *wscale = (int)v;
            }
            off += 4;
        } else if (type == 1) {                          /* string */
            size_t sl;
            if (off + 4 > n) return -1;
            sl = (size_t)(msb ? lt_rd_be(d + off, 4) : lt_rd_le(d + off, 4));
            if (sl > n) return -1;
            off += 4 + ((sl + 3) & ~(size_t)3);
        } else if (type == 2) {                          /* colour: 4 x CARD16 */
            off += 8;
        } else {
            return -1;
        }
        if (off > n) return -1;
    }
    return 0;
}

/* GetProperty (op 20) of the whole property; reply stays in x->reply */
static int get_prop(x11 *x, lt_buf *b, lt_u32 win, lt_u32 prop) {
    req_begin(b, 20, 0);
    p32(x, b, win); p32(x, b, prop); p32(x, b, 0);
    p32(x, b, 0); p32(x, b, 16384);
    if (req_end(x, b) < 0) return -1;
    if (wait_reply(x, x->seq, 5000) < 0) { drop_reply(x); return -1; }
    return 0;
}

static void fetch_xsettings(x11 *x, lt_buf *b) {
    int sq0 = 0, sq1 = 0;
    lt_u32 sel = 0, prop = 0, owner = 0;
    intern_send(x, b, "_XSETTINGS_S0", &sq0);
    intern_send(x, b, "_XSETTINGS_SETTINGS", &sq1);
    if (wait_reply(x, sq0, 5000) == 0) sel = r32(x, x->reply + 8);
    drop_reply(x);
    if (wait_reply(x, sq1, 5000) == 0) prop = r32(x, x->reply + 8);
    drop_reply(x);
    if (sel == 0 || prop == 0) return;
    req_begin(b, 23, 0);                                 /* GetSelectionOwner */
    p32(x, b, sel);
    if (req_end(x, b) < 0) return;
    if (wait_reply(x, x->seq, 5000) == 0) owner = r32(x, x->reply + 8);
    drop_reply(x);
    if (owner == 0) return;
    if (get_prop(x, b, owner, prop) == 0) {
        if (x->reply[1] == 8) {
            size_t n = (size_t)r32(x, x->reply + 16), avail = x->reply_len - 32;
            if (n > avail) n = avail;
            (void)lt_x11_parse_xsettings(x->reply + 32, n, &x->xs_dpi, &x->xs_wscale);
        }
        drop_reply(x);
    }
}

/* Physical scale of a monitor from its pixel and millimetre size (EDID via RandR).
 * Laptop and desktop panels are designed around roughly 120 dpi at their viewing
 * distance, so the factor is dpi / 120 rounded to a 25% step; 0 when the size is
 * missing or implausible (projectors and some docks report 0 or tiny values), 1.0
 * for ordinary-density screens. Uses the diagonal so rotation does not matter. */
double lt_x11_dpi_scale(int px_w, int px_h, int mm_w, int mm_h) {
    double dpx, dmm, dpi, s;
    if (px_w <= 0 || px_h <= 0 || mm_w < 100 || mm_h < 60) return 0.0;
    dpx = sqrt((double)px_w * (double)px_w + (double)px_h * (double)px_h);
    dmm = sqrt((double)mm_w * (double)mm_w + (double)mm_h * (double)mm_h);
    dpi = dpx * 25.4 / dmm;
    if (dpi < 60.0 || dpi > 700.0) return 0.0;
    s = dpi / 120.0;
    if (s < 1.15) return 1.0;
    s = (double)(int)(s * 4.0 + 0.5) / 4.0;
    return s > 3.0 ? 3.0 : s;
}

/* RandR 1.3: every connected output with a CRTC -> position, pixels, millimetres */
static void fetch_randr(x11 *x, lt_buf *b) {
    static const char name[] = "RANDR";
    int major, i, nout, ncrtc;
    lt_u32 outs[16], ctime, primary = 0;
    req_begin(b, 98, 0);                                    /* QueryExtension */
    p16(x, b, 5); p16(x, b, 0);
    lt_buf_append(b, name, 5); lt_buf_append(b, "\0\0\0", 3);
    if (req_end(x, b) < 0) return;
    if (wait_reply(x, x->seq, 5000) < 0) { drop_reply(x); return; }
    major = x->reply[8] ? x->reply[9] : 0;
    drop_reply(x);
    if (major == 0) return;
    req_begin(b, major, 0);                                 /* RRQueryVersion 1.3 */
    p32(x, b, 1); p32(x, b, 3);
    if (req_end(x, b) < 0) return;
    if (wait_reply(x, x->seq, 5000) < 0) { drop_reply(x); return; }
    i = (int)r32(x, x->reply + 8) * 100 + (int)r32(x, x->reply + 12);
    drop_reply(x);
    if (i < 103) return;
    req_begin(b, major, 31);                                /* RRGetOutputPrimary */
    p32(x, b, x->root);
    if (req_end(x, b) == 0 && wait_reply(x, x->seq, 5000) == 0) primary = r32(x, x->reply + 8);
    drop_reply(x);
    req_begin(b, major, 25);                                /* RRGetScreenResourcesCurrent */
    p32(x, b, x->root);
    if (req_end(x, b) < 0) return;
    if (wait_reply(x, x->seq, 5000) < 0) { drop_reply(x); return; }
    ctime = r32(x, x->reply + 12);
    ncrtc = (int)r16(x, x->reply + 16);
    nout = (int)r16(x, x->reply + 18);
    if ((size_t)(32 + 4 * (ncrtc + nout)) > x->reply_len) { drop_reply(x); return; }
    if (nout > 16) nout = 16;
    for (i = 0; i < nout; i++) outs[i] = r32(x, x->reply + 32 + 4 * (size_t)ncrtc + 4 * (size_t)i);
    drop_reply(x);
    for (i = 0; i < nout && x->n_mon < 8; i++) {
        lt_u32 crtc = 0;
        int mmw = 0, mmh = 0, connected = 0;
        req_begin(b, major, 9);                             /* RRGetOutputInfo */
        p32(x, b, outs[i]); p32(x, b, ctime);
        if (req_end(x, b) < 0) return;
        if (wait_reply(x, x->seq, 5000) == 0 && x->reply_len >= 36) {
            crtc = r32(x, x->reply + 12);
            mmw = (int)r32(x, x->reply + 16);
            mmh = (int)r32(x, x->reply + 20);
            connected = x->reply[24] == 0;
        }
        drop_reply(x);
        if (!connected || crtc == 0) continue;
        req_begin(b, major, 20);                            /* RRGetCrtcInfo */
        p32(x, b, crtc); p32(x, b, ctime);
        if (req_end(x, b) < 0) return;
        if (wait_reply(x, x->seq, 5000) == 0 && x->reply_len >= 32) {
            int k = x->n_mon;
            x->mon[k].x = (int)(lt_s16)r16(x, x->reply + 12);
            x->mon[k].y = (int)(lt_s16)r16(x, x->reply + 14);
            x->mon[k].w = (int)r16(x, x->reply + 16);
            x->mon[k].h = (int)r16(x, x->reply + 18);
            x->mon[k].mm_w = mmw;
            x->mon[k].mm_h = mmh;
            x->mon[k].primary = outs[i] == primary;
            if (x->mon[k].w > 0 && x->mon[k].h > 0) x->n_mon++;
        }
        drop_reply(x);
    }
}

static void fetch_resources(x11 *x, lt_buf *b) {
    if (get_prop(x, b, x->root, 23) == 0) {
        if (x->reply[1] == 8) {
            size_t n = (size_t)r32(x, x->reply + 16), avail = x->reply_len - 32;
            char *t;
            if (n > avail) n = avail;
            t = (char *)lt_malloc(n + 1);
            memcpy(t, x->reply + 32, n);
            t[n] = '\0';
            x->xft_dpi = lt_x11_parse_xft_dpi(t);
            lt_free(t);
        }
        drop_reply(x);
    }
}

/* The largest scale any source asks for wins: desktops differ in which one they keep
 * current (an Xresources file can hold a stale 96 while XSETTINGS says 192). With no
 * source at all, a clearly high-DPI panel (by its reported size) gets an integer scale. */
double lt_x11_pick_scale(double xft_dpi, double xs_dpi, int xs_wscale, double gdk, double qt,
                         int root_w, int mm_w) {
    double s = 0.0;
    if (xft_dpi > 0.0 && xft_dpi / 96.0 > s) s = xft_dpi / 96.0;
    if (xs_dpi > 0.0 && xs_dpi / 96.0 > s) s = xs_dpi / 96.0;
    if (xs_wscale >= 1 && (double)xs_wscale > s) s = (double)xs_wscale;
    if (gdk >= 1.0 && gdk <= 8.0 && gdk > s) s = gdk;
    if (qt >= 0.5 && qt <= 8.0 && qt > s) s = qt;
    if (s <= 0.0 && root_w > 0 && mm_w > 0) {
        double dpi = (double)root_w * 25.4 / (double)mm_w;
        if (dpi >= 96.0 * 1.75 && dpi <= 1000.0) s = (double)(int)(dpi / 96.0 + 0.25);
    }
    return s > 0.0 ? s : 1.0;
}

/* the monitor the window opens on: the one holding the requested position, else the
 * primary output, else the first; -1 when RandR gave nothing */
static int pick_monitor(const x11 *x) {
    int i;
    if (x->init_flags & LT_GEOM_POS) {
        for (i = 0; i < x->n_mon; i++) {
            if (x->init_x >= x->mon[i].x && x->init_x < x->mon[i].x + x->mon[i].w &&
                x->init_y >= x->mon[i].y && x->init_y < x->mon[i].y + x->mon[i].h) return i;
        }
    }
    for (i = 0; i < x->n_mon; i++) {
        if (x->mon[i].primary) return i;
    }
    return x->n_mon > 0 ? 0 : -1;
}

static double x_scale_hint(lt_backend *be) {
    x11 *x = (x11 *)be->impl;
    const char *e;
    double gdk = 0.0, qt = 0.0, desk, phys = 0.0, s;
    int m;
    if (!x) return 1.0;
    e = getenv("GDK_SCALE");
    if (e) gdk = atof(e);
    e = getenv("QT_SCALE_FACTOR");
    if (e) qt = atof(e);
    /* what the desktop asks for (no physical fallback here) */
    desk = lt_x11_pick_scale(x->xft_dpi, x->xs_dpi, x->xs_wscale, gdk, qt, 0, 0);
    m = pick_monitor(x);
    if (m >= 0) phys = lt_x11_dpi_scale(x->mon[m].w, x->mon[m].h, x->mon[m].mm_w, x->mon[m].mm_h);
    /* An explicit desktop setting above 100% wins. Otherwise (nothing set, or the
     * common 96 dpi default that many desktops write regardless of the panel) the
     * monitor's measured density decides; the core-protocol size is a last resort. */
    if (desk > 1.01) s = desk;
    else if (phys > 0.0) s = phys;
    else s = lt_x11_pick_scale(0.0, 0.0, 0, 0.0, 0.0, x->root_w, x->mm_w);
    if (!x->scale_logged && getenv("LT_SCALE_DEBUG") != NULL) {
        x->scale_logged = 1;                    /* once: the hint is queried repeatedly */
        fprintf(stderr, "x11 scale: Xft.dpi=%.0f xsettings dpi=%.0f window-scale=%d GDK_SCALE=%.2f "
                "QT_SCALE_FACTOR=%.2f -> desktop %.2f\n", x->xft_dpi, x->xs_dpi, x->xs_wscale, gdk, qt, desk);
        for (m = 0; m < x->n_mon; m++) {
            fprintf(stderr, "x11 scale: monitor %d%s %dx%d+%d+%d %dx%d mm -> %.2f\n", m,
                    x->mon[m].primary ? " (primary)" : "", x->mon[m].w, x->mon[m].h, x->mon[m].x,
                    x->mon[m].y, x->mon[m].mm_w, x->mon[m].mm_h,
                    lt_x11_dpi_scale(x->mon[m].w, x->mon[m].h, x->mon[m].mm_w, x->mon[m].mm_h));
        }
        fprintf(stderr, "x11 scale: chosen %.2f\n", s);
    }
    return s;
}

static void send_size_hints(x11 *x, lt_buf *b) {
    lt_u32 h[18];
    lt_u8 raw[72];
    int i;
    memset(h, 0, sizeof h);
    if (x->minw > 0 && x->minh > 0) { h[0] |= 16; h[5] = (lt_u32)x->minw; h[6] = (lt_u32)x->minh; }
    if (x->init_flags & LT_GEOM_POS) {
        h[0] |= 4; h[1] = (lt_u32)x->init_x; h[2] = (lt_u32)x->init_y;
    }
    if (!h[0] || !x->win) return;
    for (i = 0; i < 18; i++) {
        if (x->msb) lt_wr_be(raw + 4 * i, 4, h[i]); else lt_wr_le(raw + 4 * i, 4, h[i]);
    }
    change_prop(x, b, 40, 41, 32, raw, 18);
}

static void x_set_min_size(lt_backend *be, int w, int h) {
    x11 *x = (x11 *)be->impl;
    lt_buf b;
    if (!x) return;
    x->minw = w; x->minh = h;
    if (x->win && !x->dead) {
        lt_buf_init(&b);
        send_size_hints(x, &b);
        lt_buf_free(&b);
    }
}

static int x_screen_size(lt_backend *be, int *w, int *h) {
    x11 *x = (x11 *)be->impl;
    if (!x || x->root_w <= 0 || x->root_h <= 0) return 0;
    if (w) *w = x->root_w;
    if (h) *h = x->root_h;
    return 1;
}

static void x_set_initial_geometry(lt_backend *be, int xx, int yy, int flags) {
    x11 *x = (x11 *)be->impl;
    if (!x) return;
    x->init_x = xx; x->init_y = yy; x->init_flags = flags;
}

static int x_get_geometry(lt_backend *be, int *px, int *py, int *maxd) {
    x11 *x = (x11 *)be->impl;
    lt_buf b;
    int ok = 0, mh = 0, mv = 0;
    if (!x || !x->win || x->dead) return 0;
    lt_buf_init(&b);
    req_begin(&b, 40, 0);
    p32(x, &b, x->win); p32(x, &b, x->root); p16(x, &b, 0); p16(x, &b, 0);
    if (req_end(x, &b) == 0 && wait_reply(x, x->seq, 3000) == 0) {
        if (px) *px = r16s(x, x->reply + 12);
        if (py) *py = r16s(x, x->reply + 14);
        ok = 1;
    }
    drop_reply(x);
    if (x->a_wmstate && get_prop(x, &b, x->win, x->a_wmstate) == 0) {
        if (x->reply[1] == 32) {
            size_t n = (size_t)r32(x, x->reply + 16), i;
            if (n > (x->reply_len - 32) / 4) n = (x->reply_len - 32) / 4;
            for (i = 0; i < n; i++) {
                lt_u32 a = r32(x, x->reply + 32 + 4 * i);
                if (a && a == x->a_maxh) mh = 1;
                if (a && a == x->a_maxv) mv = 1;
            }
        }
        drop_reply(x);
    }
    if (maxd) *maxd = (mh && mv) ? 1 : 0;
    lt_buf_free(&b);
    return ok;
}

/* EWMH: ask the window manager to add/remove _NET_WM_STATE_FULLSCREEN (ClientMessage to root) */
static void x_set_fullscreen(lt_backend *be, int on) {
    x11 *x = (x11 *)be->impl;
    lt_buf b;
    if (!x || !x->win || x->dead || !x->a_wmstate || !x->a_fs) return;
    if ((on ? 1 : 0) == x->fullscreen) return;
    lt_buf_init(&b);
    req_begin(&b, 25, 0);
    p32(x, &b, x->root);
    p32(x, &b, (1UL << 20) | (1UL << 19));
    p8(&b, 33); p8(&b, 32); p16(x, &b, 0);
    p32(x, &b, x->win);
    p32(x, &b, x->a_wmstate);
    p32(x, &b, on ? 1UL : 0UL);
    p32(x, &b, x->a_fs);
    p32(x, &b, 0); p32(x, &b, 1); p32(x, &b, 0);
    (void)req_end(x, &b);
    lt_buf_free(&b);
    x->fullscreen = on ? 1 : 0;
}

/* Bell (opcode 104): one-word request, the data byte is the volume in percent of the base
 * volume (-100..100); 0 = the user's configured bell volume */
static void x_beep(lt_backend *be) {
    x11 *x = (x11 *)be->impl;
    lt_buf b;
    if (!x || x->dead) return;
    lt_buf_init(&b);
    req_begin(&b, 104, 0);
    (void)req_end(x, &b);
    lt_buf_free(&b);
}

static int x_open(lt_backend *be, const char *title, int w, int h) {
    x11 *x = (x11 *)be->impl;
    lt_buf b;
    lt_u8 tmp[4];
    static const char cls[] = "clibretune\0clibretune"; /* WM_CLASS: instance, class, each NUL-ended */
    if (!x || x->dead) return -1;
    if (x->win) return 0;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    x->w = w; x->h = h;
    x->win = alloc_id(x);
    x->gc = alloc_id(x);
    lt_buf_init(&b);
    req_begin(&b, 1, x->depth);
    p32(x, &b, x->win); p32(x, &b, x->root);
    p16(x, &b, (lt_u32)(x->init_flags & LT_GEOM_POS ? x->init_x : 0));
    p16(x, &b, (lt_u32)(x->init_flags & LT_GEOM_POS ? x->init_y : 0));
    p16(x, &b, (lt_u32)w); p16(x, &b, (lt_u32)h);
    p16(x, &b, 0); p16(x, &b, 1); /* border, InputOutput */
    p32(x, &b, x->rootvis);
    /* BackPixmap None + NorthWest bit gravity: on resize the server keeps the old
     * pixels instead of clearing to a background colour, so dragging a corner does
     * not flash black before the next frame arrives */
    p32(x, &b, 0x1 | 0x10 | 0x800);
    p32(x, &b, 0); /* back pixmap: None */
    p32(x, &b, 1); /* bit gravity: NorthWest */
    p32(x, &b, 0x1UL | 0x2 | 0x4 | 0x8 | 0x40 | 0x8000UL | 0x20000UL | 0x200000UL);
    req_end(x, &b);
    /* GC: no values (graphics-exposures default True; turn off via mask 0x10000 = 0) */
    req_begin(&b, 55, 0);
    p32(x, &b, x->gc); p32(x, &b, x->win);
    p32(x, &b, 0x10000UL);
    p32(x, &b, 0);
    req_end(x, &b);
    set_title_impl(be, title ? title : "clibretune");
    change_prop(x, &b, 67, 31, 8, cls, (int)sizeof(cls));
    if (x->a_prot && x->a_del) {
        if (x->msb) lt_wr_be(tmp, 4, x->a_del); else lt_wr_le(tmp, 4, x->a_del);
        change_prop(x, &b, x->a_prot, 4, 32, tmp, 1);
    }
    send_size_hints(x, &b);
    if ((x->init_flags & LT_GEOM_MAX) && x->a_wmstate && x->a_maxh && x->a_maxv) {
        lt_u8 at[8];
        if (x->msb) { lt_wr_be(at, 4, x->a_maxh); lt_wr_be(at + 4, 4, x->a_maxv); }
        else { lt_wr_le(at, 4, x->a_maxh); lt_wr_le(at + 4, 4, x->a_maxv); }
        change_prop(x, &b, x->a_wmstate, 4, 32, at, 2);
    }
    req_begin(&b, 8, 0);
    p32(x, &b, x->win);
    req_end(x, &b);
    lt_buf_free(&b);
    return x->dead ? -1 : 0;
}

static void x_close(lt_backend *be) {
    x11 *x = (x11 *)be->impl;
    lt_buf b;
    if (!x) return;
    shm_release(x);
    if (x->win && !x->dead) {
        lt_buf_init(&b);
        req_begin(&b, 60, 0); p32(x, &b, x->gc); req_end(x, &b);
        req_begin(&b, 4, 0); p32(x, &b, x->win); req_end(x, &b);
        lt_buf_free(&b);
    }
    x_free(x);
    be->impl = NULL;
}

static int x_poll(lt_backend *be, lt_event *ev, int timeout_ms) {
    x11 *x = (x11 *)be->impl;
    double end = 0;
    int first = 1;
    if (!x) return 0;
    (void)xflush(x);                     /* the frame's queued images */
    x->in_frame = 0;                     /* the next present starts a new frame */
    if (timeout_ms > 0) end = lt_plat_now_ms() + timeout_ms;
    for (;;) {
        int slice;
        if (x->exp_ready) expose_repaint(x);
        if (x->q_count > 0) {
            *ev = x->q[x->q_head];
            x->q_head = (x->q_head + 1) % XQ_CAP;
            x->q_count--;
            return 1;
        }
        if (process_packet(x)) continue;
        if (x->dead) {
            if (first || !x->waiting) {
                x->waiting = 0;
            }
            if (x->win) { x->win = 0; q_simple(x, LT_EV_QUIT); continue; }
            return 0;
        }
        first = 0;
        if (timeout_ms < 0) slice = 1000;
        else if (timeout_ms == 0) slice = 0;
        else {
            double left = end - lt_plat_now_ms();
            if (left <= 0) slice = 0; else slice = (int)left + 1;
        }
        {
            int n = fill(x, slice);
            if (n > 0) continue;
            if (n < 0) continue; /* dead: handled above */
        }
        if (timeout_ms < 0) continue;
        return 0;
    }
}

static void x_size(lt_backend *be, int *w, int *h) {
    x11 *x = (x11 *)be->impl;
    if (w) *w = x ? x->w : 0;
    if (h) *h = x ? x->h : 0;
}

/* ---- MIT-SHM ---- */
/* bytes per image row of width w in the server's ZPixmap format */
static size_t row_bytes(const x11 *x, int w) {
    return (size_t)((((long)w * x->bpp) + x->spad - 1) / x->spad) * (size_t)x->spad / 8U;
}

/* MIT-SHM present and usable? (one-time QueryExtension + ShmQueryVersion at startup) */
static void shm_probe(x11 *x, lt_buf *b) {
    static const char name[] = "MIT-SHM";
    const char *e = getenv("LT_X11_SHM");
    int major, event;
    x->shm_state = -1;
    if (!x->local || (e != NULL && e[0] == '0')) return;
    req_begin(b, 98, 0);                                    /* QueryExtension */
    p16(x, b, 7); p16(x, b, 0);
    lt_buf_append(b, name, 7); lt_buf_append(b, "\0", 1);
    if (req_end(x, b) < 0) return;
    if (wait_reply(x, x->seq, 5000) < 0) { drop_reply(x); return; }
    major = x->reply[8] ? x->reply[9] : 0;
    event = x->reply[10];
    drop_reply(x);
    if (major == 0) return;
    req_begin(b, major, 0);                                 /* ShmQueryVersion */
    if (req_end(x, b) < 0) return;
    if (wait_reply(x, x->seq, 5000) < 0) { drop_reply(x); return; }
    if (x->reply_len >= 12 && (r16(x, x->reply + 8) > 1 ||
                               (r16(x, x->reply + 8) == 1 && r16(x, x->reply + 10) >= 1))) {
        x->shm_major = major;
        x->shm_event = event;
        x->shm_state = 1;
    }
    drop_reply(x);
}

/* wait until the server finished reading the segment (completion events) */
static void shm_wait(x11 *x) {
    double end;
    if (x->shm_busy <= 0) return;
    if (xflush(x) < 0) return;
    end = lt_plat_now_ms() + XSHM_WAIT_MS;
    while (x->shm_busy > 0 && !x->dead && !x->shm_err) {
        double left;
        if (process_packet(x)) continue;
        left = end - lt_plat_now_ms();
        if (left <= 0) {
            fprintf(stderr, "x11: no MIT-SHM completion from the server, using PutImage\n");
            x->shm_err = 1;
            break;
        }
        if (fill(x, (int)left + 1) < 0) break;
    }
}

/* the server stops using the segment; our mapping stays (the app may still draw into it)
 * until shm_release */
static void shm_detach(x11 *x) {
    lt_buf b;
    if (x->seg_attached && !x->dead) {
        lt_buf_init(&b);
        req_begin(&b, x->shm_major, 2);                     /* ShmDetach */
        p32(x, &b, x->seg_xid);
        (void)req_end(x, &b);
        lt_buf_free(&b);
    }
    x->seg_attached = 0;
    x->shm_busy = 0;
}

static void shm_release(x11 *x) {
    shm_detach(x);
    if (x->seg != NULL) lt_shm_destroy(x->seg);
    x->seg = NULL;
}

/* give up on MIT-SHM for this connection; images sent through it may be lost: repaint */
static void shm_fail(x11 *x) {
    int had = x->seg_attached;
    x->shm_state = -1;
    x->shm_err = 0;
    shm_detach(x);
    if (had) {
        fprintf(stderr, "x11: MIT-SHM failed, using PutImage\n");
        x->img_valid = 0;
        q_simple(x, LT_EV_EXPOSE);
    }
}

/* Does the server really see our segment? Inside a container or sandbox with its own IPC
 * namespace (Docker sharing /tmp/.X11-unix, Flatpak without --share=ipc) the same shmid can
 * name nothing (attach error) or a different segment (silent garbage on screen). A pattern is
 * put into a 4x1 pixmap through the segment and read back with GetImage. This is the one
 * round trip of an attach (first frame, window growth), never one per frame; errors for the
 * attach arrive before its reply. 1 = verified. */
static int shm_verify(x11 *x, lt_buf *b) {
    lt_u32 pat[4];
    lt_canvas pc;
    lt_u8 *img = (lt_u8 *)lt_shm_addr(x->seg);
    size_t rb = row_bytes(x, 4), i;
    lt_u32 pix = alloc_id(x), id = (lt_u32)lt_shm_id(x->seg);
    int ok = 0;
    for (i = 0; i < 4; i++)
        pat[i] = (lt_u32)(((unsigned long)id * 2654435761UL + (unsigned long)(i + 1) * 0x9E3779B9UL)
                          & 0xFFFFFFUL);
    pc.px = pat; pc.w = 4; pc.h = 1; pc.pitch = 4;
    conv_rows(x, &pc, lt_rect_make(0, 0, 4, 1), img, rb, 0, 0);
    req_begin(b, 53, x->depth);                             /* CreatePixmap 4x1 */
    p32(x, b, pix); p32(x, b, x->win); p16(x, b, 4); p16(x, b, 1);
    if (req_end(x, b) < 0) return 0;
    req_begin(b, x->shm_major, 3);                          /* ShmPutImage, no event */
    p32(x, b, pix); p32(x, b, x->gc);
    p16(x, b, 4); p16(x, b, 1); p16(x, b, 0); p16(x, b, 0); p16(x, b, 4); p16(x, b, 1);
    p16(x, b, 0); p16(x, b, 0);
    p8(b, x->depth); p8(b, 2); p8(b, 0); p8(b, 0);
    p32(x, b, x->seg_xid); p32(x, b, 0);
    if (req_end(x, b) < 0) return 0;
    req_begin(b, 73, 2);                                    /* GetImage, ZPixmap */
    p32(x, b, pix); p16(x, b, 0); p16(x, b, 0); p16(x, b, 4); p16(x, b, 1);
    p32(x, b, 0xFFFFFFFFUL);
    if (req_end(x, b) == 0 && wait_reply(x, x->seq, 5000) == 0 && x->reply_len >= 32 + rb) {
        const lt_u8 *q = x->reply + 32;
        ok = 1;
        for (i = 0; i < 4; i++) {
            if (x->bpp == 32) {     /* compare the 24 colour bits; the pad byte is undefined */
                lt_u32 got = x->img_msb ? lt_rd_be(q + 4 * i, 4) : lt_rd_le(q + 4 * i, 4);
                lt_u32 sent = x->img_msb ? lt_rd_be(img + 4 * i, 4) : lt_rd_le(img + 4 * i, 4);
                if (((got ^ sent) & 0xFFFFFFUL) != 0) ok = 0;
            } else if (q[2 * i] != img[2 * i] || q[2 * i + 1] != img[2 * i + 1]) {
                ok = 0;
            }
        }
    }
    drop_reply(x);
    req_begin(b, 54, 0);                                    /* FreePixmap */
    p32(x, b, pix);
    (void)req_end(x, b);
    return ok && !x->shm_err;
}

/* a segment of at least `need` bytes attached by the server; 0 ok, -1 = use PutImage */
static int shm_ensure(x11 *x, size_t need) {
    lt_buf b;
    size_t cap, screen;
    int ok;
    if (x->shm_state <= 0) return -1;
    if (x->shm_err) { shm_fail(x); return -1; }
    if (x->seg != NULL && x->seg_attached && lt_shm_size(x->seg) >= need) return 0;
    shm_wait(x);
    shm_release(x);
    /* grow with slack so an interactive resize does not re-attach every frame */
    cap = need + need / 4;
    screen = row_bytes(x, x->root_w) * (size_t)(x->root_h > 0 ? x->root_h : 0);
    if (cap > screen) cap = LT_MAX(need, screen);
    x->seg = lt_shm_create(cap);
    if (x->seg == NULL) {
        x->shm_state = -1;
        return -1;
    }
    if (x->seg_xid == 0) x->seg_xid = alloc_id(x);
    lt_buf_init(&b);
    req_begin(&b, x->shm_major, 1);                         /* ShmAttach, read-only */
    p32(x, &b, x->seg_xid);
    p32(x, &b, (lt_u32)lt_shm_id(x->seg));
    p8(&b, 1); p8(&b, 0); p8(&b, 0); p8(&b, 0);
    ok = req_end(x, &b) == 0 && shm_verify(x, &b);
    if (!ok) {
        if (!x->dead) {                                     /* ShmDetach (errors ignored) */
            req_begin(&b, x->shm_major, 2);
            p32(x, &b, x->seg_xid);
            (void)req_end(x, &b);
        }
        lt_buf_free(&b);
        lt_shm_destroy(x->seg);
        x->seg = NULL;
        x->shm_err = 0;
        x->shm_state = -1;
        if (getenv("LT_X11_DEBUG") != NULL)
            fprintf(stderr, "x11: the server cannot use our MIT-SHM segment, using PutImage\n");
        return -1;
    }
    lt_buf_free(&b);
    x->seg_attached = 1;
    lt_shm_unlink(x->seg);          /* reclaimed by the kernel once both sides detach */
    return 0;
}

/* copy rectangle r of the canvas into an image with row stride `stride`, at (img_x, img_y);
 * when the server format equals the canvas words a row is one memcpy */
static void conv_rows(const x11 *x, const lt_canvas *c, lt_rect r, lt_u8 *img, size_t stride,
                      int img_x, int img_y) {
    int yy, xx;
    for (yy = 0; yy < r.h; yy++) {
        const lt_u32 *src = c->px + (size_t)(r.y + yy) * (size_t)c->pitch + (size_t)r.x;
        lt_u8 *dst = img + (size_t)(img_y + yy) * stride + (size_t)img_x * (size_t)(x->bpp / 8);
        if (x->native) {
            memcpy(dst, src, (size_t)r.w * 4U);
        } else if (x->bpp == 32 && !x->img_msb) {
            for (xx = 0; xx < r.w; xx++) {          /* B G R pad: little-endian 0x00RRGGBB */
                lt_u32 px = src[xx];
                dst[0] = (lt_u8)px; dst[1] = (lt_u8)(px >> 8);
                dst[2] = (lt_u8)(px >> 16); dst[3] = 0;
                dst += 4;
            }
        } else if (x->bpp == 32) {
            for (xx = 0; xx < r.w; xx++) {          /* pad R G B */
                lt_u32 px = src[xx];
                dst[0] = 0; dst[1] = (lt_u8)(px >> 16);
                dst[2] = (lt_u8)(px >> 8); dst[3] = (lt_u8)px;
                dst += 4;
            }
        } else {
            for (xx = 0; xx < r.w; xx++) {          /* 16 bpp 5-6-5 */
                lt_u32 px = src[xx];
                lt_u32 v = (lt_u32)((((px >> 19) & 0x1FUL) << 11) |
                                    (((px >> 10) & 0x3FUL) << 5) | ((px >> 3) & 0x1FUL));
                if (x->img_msb) { dst[0] = (lt_u8)(v >> 8); dst[1] = (lt_u8)v; }
                else { dst[0] = (lt_u8)v; dst[1] = (lt_u8)(v >> 8); }
                dst += 2;
            }
        }
    }
}

/* ShmPutImage of rectangle r (clipped to canvas and window); 0 sent, -1 = use PutImage.
 * notify: ask for a completion event (the server handles requests in order, so the last
 * image of a frame stands for all of them) */
static int shm_present(x11 *x, lt_canvas *c, lt_rect r, int notify) {
    int tw, th;
    size_t at;
    lt_u32 *seg_px = x->seg != NULL ? (lt_u32 *)lt_shm_addr(x->seg) : NULL;
    if (x->shm_state <= 0) return -1;
    if (x->shm_err) { shm_fail(x); return -1; }
    if (seg_px != NULL && c->px == seg_px) {
        /* zero copy: the app drew into the segment (canvas_pixels waited for the server) */
        if (!x->seg_attached || !x->native ||
            (size_t)c->pitch * (size_t)c->h * 4U > lt_shm_size(x->seg)) return -1;
        tw = c->pitch;
        th = c->h;
    } else {
        tw = c->w;
        th = c->h;
        if (shm_ensure(x, row_bytes(x, tw) * (size_t)th) < 0) return -1;
        if (!x->in_frame) {
            /* first write of a frame: the previous frame's images must have been read (the
             * rectangles of one frame are disjoint, so later ones need no wait); normally
             * the completions arrived long ago and this does not block */
            shm_wait(x);
            if (x->shm_err) { shm_fail(x); return -1; }
        }
        conv_rows(x, c, r, (lt_u8 *)lt_shm_addr(x->seg), row_bytes(x, tw), r.x, r.y);
    }
    if (tw > 65535 || th > 65535) return -1;
    x->in_frame = 1;
    at = out_begin(x, x->shm_major, 3);                     /* ShmPutImage */
    p32(x, &x->out, x->win); p32(x, &x->out, x->gc);
    p16(x, &x->out, (lt_u32)tw); p16(x, &x->out, (lt_u32)th);
    p16(x, &x->out, (lt_u32)r.x); p16(x, &x->out, (lt_u32)r.y);
    p16(x, &x->out, (lt_u32)r.w); p16(x, &x->out, (lt_u32)r.h);
    p16(x, &x->out, (lt_u32)r.x); p16(x, &x->out, (lt_u32)r.y);
    p8(&x->out, x->depth); p8(&x->out, 2); p8(&x->out, notify ? 1 : 0); p8(&x->out, 0);
    p32(x, &x->out, x->seg_xid);
    p32(x, &x->out, 0);
    if (notify) x->shm_busy++;
    (void)out_end(x, at);
    return 0;
}

/* PutImage requests (split to the maximum request size), queued in the output buffer */
static void put_image(x11 *x, const lt_canvas *c, lt_rect r) {
    int bpp_bytes = x->bpp / 8, limit, cw, rows, y0, x0;
    limit = x->maxreq * 4 - 24 - 8; /* data bytes per request */
    if (limit > 262144 - 32) limit = 262144 - 32;
    cw = LT_MIN(r.w, limit / bpp_bytes);
    if (cw < 1) return;
    rows = limit / (int)row_bytes(x, cw);
    if (rows < 1) rows = 1;
    for (y0 = r.y; y0 < r.y + r.h; y0 += rows) {
        int sh = LT_MIN(rows, r.y + r.h - y0);
        for (x0 = r.x; x0 < r.x + r.w; x0 += cw) {
            int sw = LT_MIN(cw, r.x + r.w - x0);
            size_t rb = row_bytes(x, sw), at = out_begin(x, 72, 2);
            p32(x, &x->out, x->win); p32(x, &x->out, x->gc);
            p16(x, &x->out, (lt_u32)sw); p16(x, &x->out, (lt_u32)sh);
            p16(x, &x->out, (lt_u32)x0); p16(x, &x->out, (lt_u32)y0);
            p8(&x->out, 0); p8(&x->out, x->depth); p8(&x->out, 0); p8(&x->out, 0);
            lt_buf_reserve(&x->out, rb * (size_t)sh + 8);
            if (!x->native)             /* row padding bytes; native rows are fully written */
                memset(x->out.data + x->out.len, 0, rb * (size_t)sh);
            conv_rows(x, c, lt_rect_make(x0, y0, sw, sh), (lt_u8 *)x->out.data + x->out.len, rb,
                      0, 0);
            x->out.len += rb * (size_t)sh;
            if (out_end(x, at) < 0) return;
        }
    }
}

static lt_rect clip_present(const x11 *x, const lt_canvas *c, lt_rect dirty) {
    return lt_rect_intersect(dirty, lt_rect_make(0, 0, LT_MIN(c->w, x->w), LT_MIN(c->h, x->h)));
}

static void present_one(x11 *x, lt_canvas *c, lt_rect dirty, int notify) {
    lt_rect r = clip_present(x, c, dirty);
    x->last = c;
    if (r.w <= 0 || r.h <= 0) return;
    if (r.x == 0 && r.y == 0 && r.w == x->w && r.h == x->h) x->img_valid = 1;
    if (shm_present(x, c, r, notify) == 0) return;
    put_image(x, c, r);
}

/* queued; written by poll() (which the app calls right after presenting), present_rects or
 * the size threshold */
static void x_present(lt_backend *be, lt_canvas *c, lt_cells *cells, lt_rect dirty) {
    x11 *x = (x11 *)be->impl;
    LT_UNUSED(cells);
    if (!x || !c || !c->px || !x->win || x->dead) return;
    present_one(x, c, dirty, 1);
}

static void x_present_rects(lt_backend *be, lt_canvas *c, const lt_rect *rects, int n) {
    x11 *x = (x11 *)be->impl;
    int i, last;
    if (!x || !c || !c->px || !x->win || x->dead || rects == NULL) return;
    for (last = n - 1; last > 0; last--) {         /* the last image that will be sent */
        lt_rect r = clip_present(x, c, rects[last]);
        if (r.w > 0 && r.h > 0) break;
    }
    for (i = 0; i < n && !x->dead; i++) present_one(x, c, rects[i], i == last);
    (void)xflush(x);
}

/* zero copy: the app's canvas memory is the shared segment */
static lt_u32 *x_canvas_pixels(lt_backend *be, int w, int h) {
    x11 *x = (x11 *)be->impl;
    if (!x || x->dead || !x->win || w <= 0 || h <= 0 || w > 65535 || h > 65535) return NULL;
    if (x->shm_state > 0 && x->shm_err) shm_fail(x);
    if (x->shm_state <= 0 || !x->native) {
        shm_release(x);                 /* the app was told to stop using it */
        return NULL;
    }
    if (shm_ensure(x, (size_t)w * (size_t)h * 4U) < 0) {
        shm_release(x);
        return NULL;
    }
    shm_wait(x);                        /* the server read the last frame: safe to draw */
    if (x->shm_err) {
        shm_fail(x);
        shm_release(x);
        return NULL;
    }
    x->in_frame = 0;
    return (lt_u32 *)lt_shm_addr(x->seg);
}

/* Expose answered from the last presented canvas */
static void expose_repaint(x11 *x) {
    lt_rect r = x->exp_box;
    x->exp_pending = x->exp_ready = 0;
    if (!x->img_valid || x->last == NULL || x->last->px == NULL || !x->win || x->dead) {
        q_simple(x, LT_EV_EXPOSE);
        return;
    }
    x->in_frame = 0;
    present_one(x, x->last, r, 1);
    (void)xflush(x);
    x->in_frame = 0;
}

lt_backend *lt_backend_x11_create(void) {
    const char *disp = getenv("DISPLAY");
    char host[256], path[512], sock[600];
    int num = 0;
    x11 *x;
    lt_backend *be;
    lt_buf b;
    int sq[9], i, local = 0;
    lt_stream *s = NULL;
    static const char *names[9] = { "WM_PROTOCOLS", "WM_DELETE_WINDOW", "_NET_WM_NAME",
                                    "UTF8_STRING", "_NET_WM_STATE",
                                    "_NET_WM_STATE_MAXIMIZED_HORZ",
                                    "_NET_WM_STATE_MAXIMIZED_VERT",
                                    "_NET_WM_STATE_FULLSCREEN", "_NET_WM_ICON" };
    if (!disp || !disp[0]) return NULL;
    if (parse_display(disp, host, sizeof host, &num, path, sizeof path) < 0) return NULL;
    if (path[0]) { s = lt_unix_connect(path); local = 1; }
    else if (host[0] == '\0') {
        lt_snprintf(sock, sizeof sock, "/tmp/.X11-unix/X%d", num);
        s = lt_unix_connect(sock);
        local = s != NULL;
        if (!s) s = lt_tcp_connect("127.0.0.1", 6000 + num, 2000);
    } else {
        s = lt_tcp_connect(host, 6000 + num, 3000);
    }
    if (!s) return NULL;
    x = (x11 *)lt_calloc(1, sizeof *x);
    lt_buf_init(&x->out);
    x->s = s;
    x->local = local;       /* MIT-SHM only over unix sockets: TCP may be ssh forwarding */
    if (do_setup(x, host, num) < 0) { x_free(x); return NULL; }
    x->native = x->bpp == 32 && x->depth == 24 && x->img_msb == x->msb;
    lt_buf_init(&b);
    if (fetch_keymap(x, &b) < 0) {
        fprintf(stderr, "x11: GetKeyboardMapping failed\n");
    }
    for (i = 0; i < 9; i++) intern_send(x, &b, names[i], &sq[i]);
    for (i = 0; i < 9; i++) {
        lt_u32 atom = 0;
        if (wait_reply(x, sq[i], 5000) == 0) atom = r32(x, x->reply + 8);
        drop_reply(x);
        if (i == 0) x->a_prot = atom;
        else if (i == 1) x->a_del = atom;
        else if (i == 2) x->a_netname = atom;
        else if (i == 3) x->a_utf8 = atom;
        else if (i == 4) x->a_wmstate = atom;
        else if (i == 5) x->a_maxh = atom;
        else if (i == 6) x->a_maxv = atom;
        else if (i == 7) x->a_fs = atom;
        else x->a_icon = atom;
    }
    fetch_resources(x, &b);
    fetch_xsettings(x, &b);
    fetch_randr(x, &b);
    shm_probe(x, &b);
    lt_buf_free(&b);
    if (x->dead) { x_free(x); return NULL; }
    be = (lt_backend *)lt_calloc(1, sizeof *be);
    be->name = "x11";
    be->rect_present = LT_TRUE;
    be->cell_mode = LT_FALSE;
    be->open = x_open;
    be->close = x_close;
    be->poll = x_poll;
    be->present = x_present;
    be->size = x_size;
    be->set_title = set_title_impl;
    be->set_clipboard = NULL;
    be->get_clipboard = NULL;
    be->scale_hint = x_scale_hint;
    be->set_min_size = x_set_min_size;
    be->screen_size = x_screen_size;
    be->set_initial_geometry = x_set_initial_geometry;
    be->get_geometry = x_get_geometry;
    be->set_fullscreen = x_set_fullscreen;
    be->beep = x_beep;
    be->present_rects = x_present_rects;
    be->canvas_pixels = x_canvas_pixels;
    be->set_icon = x_set_icon;
    be->impl = x;
    return be;
}
