/* =========================================================================
 * ArrowVortex - PIU Co-op & Biomechanical Kinematic Solver Mod (x64)
 * Modded and maintained by GreatMan
 * Architecture: x86_64 Native (64-bit)
 * ========================================================================= */
static const char* g_mod_info = "ArrowVortex PIU Co-op & Kinematics Mod - Modded by GreatMan (x64)";

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <math.h>
#include <wchar.h>

/* =========================================================================
 * Dynamic byte buffer
 * ========================================================================= */
typedef struct {
    char* data;
    size_t len;
    size_t cap;
} Buf;

static void buf_init(Buf* b, size_t init_cap) {
    b->cap = init_cap ? init_cap : 256;
    b->len = 0;
    b->data = (char*)malloc(b->cap);
}

static void buf_free(Buf* b) {
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

static void buf_reserve(Buf* b, size_t extra) {
    if (b->len + extra + 1 > b->cap) {
        size_t nc = b->cap * 2;
        while (nc < b->len + extra + 1) nc *= 2;
        b->data = (char*)realloc(b->data, nc);
        b->cap = nc;
    }
}

static void buf_append(Buf* b, const char* s, size_t n) {
    if (!n) return;
    buf_reserve(b, n);
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void buf_append_cstr(Buf* b, const char* s) {
    buf_append(b, s, strlen(s));
}

static void buf_push(Buf* b, char c) {
    buf_reserve(b, 1);
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
}

/* =========================================================================
 * String / SSC helpers
 * ========================================================================= */
static int ci_strncmp(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (!ca || !cb) return (int)ca - (int)cb;
        int la = tolower(ca), lb = tolower(cb);
        if (la != lb) return la - lb;
    }
    return 0;
}

static const char* ci_strstr_n(const char* hay, size_t hay_len, const char* needle) {
    size_t nlen = strlen(needle);
    if (!nlen || hay_len < nlen) return NULL;
    for (size_t i = 0; i <= hay_len - nlen; ++i) {
        if (ci_strncmp(hay + i, needle, nlen) == 0) return hay + i;
    }
    return NULL;
}

static int extract_tag_value(const char* blk, size_t blk_len, const char* tag, char* out, size_t out_sz) {
    const char* p = ci_strstr_n(blk, blk_len, tag);
    if (!p) return 0;
    p += strlen(tag);
    size_t rem = blk_len - (size_t)(p - blk);
    const char* semi = (const char*)memchr(p, ';', rem);
    if (!semi) return 0;
    size_t vlen = (size_t)(semi - p);
    while (vlen && isspace((unsigned char)*p)) { ++p; --vlen; }
    while (vlen && isspace((unsigned char)p[vlen - 1])) { --vlen; }
    if (vlen >= out_sz) vlen = out_sz - 1;
    memcpy(out, p, vlen);
    out[vlen] = '\0';
    return 1;
}

static int find_notes_tag(const char* blk, size_t blk_len, size_t* tag_off, size_t* body_off, size_t* semi_off) {
    const char* p = ci_strstr_n(blk, blk_len, "#NOTES2:");
    size_t tlen = 8;
    if (!p) {
        p = ci_strstr_n(blk, blk_len, "#NOTES:");
        tlen = 7;
    }
    if (!p) return 0;
    size_t bstart = (size_t)(p - blk) + tlen;
    int in_comment = 0;
    for (size_t i = bstart; i < blk_len; ++i) {
        char c = blk[i];
        if (c == '\n') in_comment = 0;
        else if (!in_comment && c == '/' && i + 1 < blk_len && blk[i + 1] == '/') in_comment = 1;
        else if (!in_comment && c == ';') {
            *tag_off = (size_t)(p - blk);
            *body_off = bstart;
            *semi_off = i;
            return 1;
        }
    }
    return 0;
}

/* =========================================================================
 * Co-op / PumpSanity / StepF2 Note Converter
 * ========================================================================= */
typedef struct {
    char ch;
    int8_t player;
} NoteCell;

static char map_brace_type(char t) {
    switch (t) {
        case '0': return '0';
        case '1': return '1';
        case '2': return '2';
        case '3': return '3';
        case '4': return '4';
        case 'M': case 'm': return 'M';
        case 'L': case 'l': return 'L';
        case 'F': case 'f': return 'F';
        default: return 'F';
    }
}

static int8_t decode_pchar(char pc, int max_players, int allow_alpha_players) {
    if (max_players <= 1) return -1;
    if (pc >= '1' && pc <= '9') {
        int p = pc - '1';
        return (p < max_players) ? (int8_t)p : 0;
    }
    if (allow_alpha_players && pc >= 'A' && pc <= 'Z') {
        int p = pc - 'A';
        return (p < max_players) ? (int8_t)p : 0;
    }
    return -1;
}

static int tokenize_row(const char* line, size_t len, int default_player,
                        int max_players, int allow_alpha_players,
                        NoteCell* out, int max_out) {
    int count = 0;
    size_t i = 0;
    while (i < len && count < max_out) {
        char ch = line[i];
        if (ch == '{') {
            size_t start = i + 1;
            int depth = 1;
            size_t j = start;
            while (j < len && depth > 0) {
                if (line[j] == '{') ++depth;
                else if (line[j] == '}') --depth;
                ++j;
            }
            size_t inner_end = (depth == 0) ? (j - 1) : j;
            const char* inner = line + start;
            size_t ilen = (inner_end > start) ? (inner_end - start) : 0;
            i = j;

            while (ilen > 0 && inner[0] == '{') {
                ++inner;
                --ilen;
            }

            char ntype = (ilen >= 1) ? inner[0] : '0';
            int has_pipe = (memchr(inner, '|', ilen) != NULL);
            char pchar = (!has_pipe && ilen >= 2) ? inner[1] : '0';
            char av_ch = map_brace_type(ntype);
            int8_t p_idx = decode_pchar(pchar, max_players, allow_alpha_players);
            if (p_idx < 0 && av_ch != '3') p_idx = (int8_t)default_player;
            out[count++] = (NoteCell){av_ch, p_idx};
        } else if (ch == '[') {
            size_t j = i + 1;
            while (j < len && line[j] != ']') ++j;
            i = (j < len) ? (j + 1) : len;
        } else if (ch == 'X' || ch == 'Y' || ch == 'Z') {
            int p = ch - 'X';
            out[count++] = (NoteCell){'1', (int8_t)((p < max_players) ? p : 0)};
            ++i;
        } else if (ch == 'x' || ch == 'y' || ch == 'z') {
            int p = ch - 'x';
            out[count++] = (NoteCell){'2', (int8_t)((p < max_players) ? p : 0)};
            ++i;
        } else if (ch == '0' || ch == '1' || ch == '2' || ch == '3' ||
                   ch == '4' || ch == 'M' || ch == 'L' || ch == 'F') {
            int8_t p_idx = (ch == '3' && default_player < 0) ? -1 : (int8_t)default_player;
            out[count++] = (NoteCell){ch, p_idx};
            ++i;
        } else if (isspace((unsigned char)ch)) {
            ++i;
        } else {
            out[count++] = (NoteCell){'0', (int8_t)default_player};
            ++i;
        }
    }
    return count;
}

typedef struct {
    char* lines_buf;
    int num_rows;
    int num_cols;
} MeasureGrid;

typedef struct {
    MeasureGrid* meas;
    int count;
    int cap;
} PlayerTrack;

static void track_ensure_meas(PlayerTrack* tr, int m_idx, int num_rows, int num_cols) {
    if (m_idx >= tr->cap) {
        int nc = tr->cap ? tr->cap * 2 : 64;
        while (nc <= m_idx) nc *= 2;
        tr->meas = (MeasureGrid*)realloc(tr->meas, nc * sizeof(MeasureGrid));
        for (int k = tr->cap; k < nc; ++k) {
            tr->meas[k].lines_buf = NULL;
            tr->meas[k].num_rows = 0;
            tr->meas[k].num_cols = num_cols;
        }
        tr->cap = nc;
    }
    while (tr->count <= m_idx) {
        int idx = tr->count++;
        int r = (idx == m_idx) ? (num_rows > 0 ? num_rows : 4) : 4;
        tr->meas[idx].num_rows = r;
        tr->meas[idx].num_cols = num_cols;
        tr->meas[idx].lines_buf = (char*)malloc((size_t)r * (size_t)num_cols);
        memset(tr->meas[idx].lines_buf, '0', (size_t)r * (size_t)num_cols);
    }
    if (num_rows > tr->meas[m_idx].num_rows) {
        int old_r = tr->meas[m_idx].num_rows;
        tr->meas[m_idx].lines_buf = (char*)realloc(tr->meas[m_idx].lines_buf, (size_t)num_rows * (size_t)num_cols);
        memset(tr->meas[m_idx].lines_buf + (size_t)old_r * (size_t)num_cols, '0', (size_t)(num_rows - old_r) * (size_t)num_cols);
        tr->meas[m_idx].num_rows = num_rows;
    }
}

typedef struct {
    const char* ptr;
    size_t len;
} Slice;

static size_t trim_note_line(const char* s, size_t len, const char** out_start) {
    for (size_t i = 0; i + 1 < len; ++i) {
        if (s[i] == '/' && s[i + 1] == '/') {
            len = i;
            break;
        }
    }
    while (len && isspace((unsigned char)*s)) { ++s; --len; }
    while (len && isspace((unsigned char)s[len - 1])) { --len; }
    *out_start = s;
    return len;
}

static int notes_need_conversion(const char* notes, size_t len, const char* stepstype, int* out_cols) {
    if (memchr(notes, '{', len) != NULL) return 1;
    int max_rows_in_m = 0;
    int cur_rows = 0;
    int first_cols = 0;
    int has_xyz = 0;

    const char* p = notes;
    const char* end = notes + len;
    while (p < end) {
        const char* nl = (const char*)memchr(p, '\n', (size_t)(end - p));
        size_t llen = nl ? (size_t)(nl - p) : (size_t)(end - p);
        const char* st;
        size_t slen = trim_note_line(p, llen, &st);
        if (slen > 0) {
            if (slen == 1 && (st[0] == ',' || st[0] == '&')) {
                if (cur_rows > max_rows_in_m) max_rows_in_m = cur_rows;
                cur_rows = 0;
            } else {
                const char* cpos = (const char*)memchr(st, ',', slen);
                if (cpos) {
                    if (cur_rows > max_rows_in_m) max_rows_in_m = cur_rows;
                    cur_rows = 0;
                } else {
                    ++cur_rows;
                    int in_ks = 0;
                    int cols = 0;
                    for (size_t k = 0; k < slen; ++k) {
                        char c = st[k];
                        if (c == '[') in_ks = 1;
                        else if (c == ']') in_ks = 0;
                        else if (!in_ks && !isspace((unsigned char)c)) {
                            ++cols;
                            if (c == 'X' || c == 'Y' || c == 'Z' || c == 'x' || c == 'y' || c == 'z')
                                has_xyz = 1;
                        }
                    }
                    if (!first_cols && cols > 0) first_cols = cols;
                }
            }
        }
        p = nl ? (nl + 1) : end;
    }
    if (cur_rows > max_rows_in_m) max_rows_in_m = cur_rows;
    *out_cols = first_cols;
    if (has_xyz || max_rows_in_m > 192) return 1;
    if (ci_strncmp(stepstype, "pump-double-p", 14) == 0 && first_cols == 5) return 1;
    return 0;
}

static void count_pipe_modifiers(const char* notes, size_t len, int* out_v, int* out_h, int* out_s) {
    *out_v = *out_h = *out_s = 0;
    for (size_t i = 0; i < len; ++i) {
        if (notes[i] != '{') continue;
        size_t j = i + 1;
        while (j < len && notes[j] != '}') ++j;
        if (j >= len) break;
        const char* inner = notes + i + 1;
        size_t ilen = j - i - 1;
        const char* pipe = (const char*)memchr(inner, '|', ilen);
        if (pipe && pipe + 1 < inner + ilen) {
            char mod = pipe[1];
            if (mod == 'v' || mod == 'V') ++(*out_v);
            else if (mod == 'h' || mod == 'H') ++(*out_h);
            else if (mod == 's' || mod == 'S') ++(*out_s);
        }
        i = j;
    }
}

static void convert_notes_body(const char* notes, size_t len, int declared_players,
                               int max_players_allowed, int allow_alpha_players,
                               Buf* out_notes, int* out_num_cols, int* out_num_players) {
    Slice raw_parts[16];
    int num_parts = 0;
    const char* cur = notes;
    const char* end = notes + len;
    while (cur <= end && num_parts < 16) {
        const char* amp = (const char*)memchr(cur, '&', (size_t)(end - cur));
        raw_parts[num_parts].ptr = cur;
        raw_parts[num_parts].len = amp ? (size_t)(amp - cur) : (size_t)(end - cur);
        ++num_parts;
        if (!amp) break;
        cur = amp + 1;
    }
    if (num_parts > max_players_allowed) max_players_allowed = num_parts;
    if (max_players_allowed > 5) max_players_allowed = 5;
    int is_single_part = (num_parts == 1);

    int num_cols = 0;
    NoteCell tmp_cells[64];
    for (int pi = 0; pi < num_parts && !num_cols; ++pi) {
        const char* p = raw_parts[pi].ptr;
        const char* pe = p + raw_parts[pi].len;
        while (p < pe && !num_cols) {
            const char* nl = (const char*)memchr(p, '\n', (size_t)(pe - p));
            size_t llen = nl ? (size_t)(nl - p) : (size_t)(pe - p);
            const char* st;
            size_t slen = trim_note_line(p, llen, &st);
            if (slen > 0 && !(slen == 1 && st[0] == ',')) {
                while (slen && *st == ',') { ++st; --slen; }
                while (slen && st[slen - 1] == ',') { --slen; }
                if (slen > 0) {
                    int tc = tokenize_row(st, slen, 0, max_players_allowed, allow_alpha_players, tmp_cells, 64);
                    if (tc > 0) num_cols = tc;
                }
            }
            p = nl ? (nl + 1) : pe;
        }
    }

    if (num_cols <= 0 || num_cols > 32) {
        buf_append(out_notes, notes, len);
        *out_num_cols = num_cols;
        *out_num_players = declared_players > 0 ? declared_players : 1;
        return;
    }

    PlayerTrack tracks[5];
    memset(tracks, 0, sizeof(tracks));
    int max_player_seen = (declared_players > 1) ? (declared_players - 1) : 0;
    if (max_player_seen > 4) max_player_seen = 4;
    int max_meas_count = 0;

    for (int pi = 0; pi < num_parts; ++pi) {
        const char* p = raw_parts[pi].ptr;
        const char* pe = p + raw_parts[pi].len;
        int m_idx = 0;

        int8_t hold_stack[32][16];
        int hold_top[32];
        memset(hold_top, 0, sizeof(hold_top));

        const char* mstart = p;
        while (mstart <= pe) {
            const char* comma = (const char*)memchr(mstart, ',', (size_t)(pe - mstart));
            const char* mend = comma ? comma : pe;

            Slice rows[1024];
            int rcount = 0;
            const char* lp = mstart;
            while (lp < mend && rcount < 1024) {
                const char* nl = (const char*)memchr(lp, '\n', (size_t)(mend - lp));
                size_t llen = nl ? (size_t)(nl - lp) : (size_t)(mend - lp);
                const char* st;
                size_t slen = trim_note_line(lp, llen, &st);
                if (slen > 0) {
                    rows[rcount].ptr = st;
                    rows[rcount].len = slen;
                    ++rcount;
                }
                lp = nl ? (nl + 1) : mend;
            }

            int out_rcount = (rcount > 192) ? 192 : (rcount > 0 ? rcount : 4);
            for (int tp = 0; tp < 5; ++tp) {
                if (tracks[tp].count > 0) {
                    track_ensure_meas(&tracks[tp], m_idx, out_rcount, num_cols);
                }
            }

            for (int r = 0; r < rcount; ++r) {
                int def_p = is_single_part ? -1 : pi;
                int tc = tokenize_row(rows[r].ptr, rows[r].len, def_p,
                                      max_players_allowed, allow_alpha_players,
                                      tmp_cells, 64);
                int dst_r = (rcount > 192) ? ((r * 192) / rcount) : r;
                if (dst_r >= out_rcount) dst_r = out_rcount - 1;

                int cols_lim = (tc < num_cols) ? tc : num_cols;
                for (int c = 0; c < cols_lim; ++c) {
                    char av_ch = tmp_cells[c].ch;
                    int8_t p_idx = tmp_cells[c].player;
                    if (av_ch == '0') continue;

                    int target_p = 0;
                    if (av_ch == '2' || av_ch == '4') {
                        target_p = (p_idx >= 0) ? p_idx : (is_single_part ? 0 : pi);
                        if (target_p > 4) target_p = 4;
                        if (hold_top[c] < 16) hold_stack[c][hold_top[c]++] = (int8_t)target_p;
                    } else if (av_ch == '3') {
                        if (p_idx >= 0) {
                            target_p = p_idx;
                            if (target_p > 4) target_p = 4;
                            for (int h = 0; h < hold_top[c]; ++h) {
                                if (hold_stack[c][h] == target_p) {
                                    for (int k = h; k + 1 < hold_top[c]; ++k)
                                        hold_stack[c][k] = hold_stack[c][k + 1];
                                    --hold_top[c];
                                    break;
                                }
                            }
                        } else if (hold_top[c] > 0) {
                            target_p = hold_stack[c][0];
                            for (int k = 0; k + 1 < hold_top[c]; ++k)
                                hold_stack[c][k] = hold_stack[c][k + 1];
                            --hold_top[c];
                        } else {
                            target_p = is_single_part ? 0 : pi;
                        }
                    } else {
                        target_p = (p_idx >= 0) ? p_idx : (is_single_part ? 0 : pi);
                    }

                    if (target_p < 0) target_p = 0;
                    if (target_p > 4) target_p = 4;
                    if (target_p > max_player_seen) max_player_seen = target_p;

                    track_ensure_meas(&tracks[target_p], m_idx, out_rcount, num_cols);
                    tracks[target_p].meas[m_idx].lines_buf[dst_r * num_cols + c] = av_ch;
                }
            }

            ++m_idx;
            if (!comma) break;
            mstart = comma + 1;
        }
        if (m_idx > max_meas_count) max_meas_count = m_idx;
    }

    int num_players = max_player_seen + 1;
    if (declared_players > num_players) num_players = declared_players;
    if (num_players < 1) num_players = 1;
    if (num_players > 5) num_players = 5;

    char empty_row[33];
    memset(empty_row, '0', (size_t)num_cols);
    empty_row[num_cols] = '\0';

    for (int p = 0; p < num_players; ++p) {
        if (p > 0) buf_append_cstr(out_notes, "\n&\n");
        for (int m = 0; m < max_meas_count; ++m) {
            if (m > 0) buf_append_cstr(out_notes, "\n,\n");
            if (m < tracks[p].count && tracks[p].meas[m].num_rows > 0) {
                MeasureGrid* mg = &tracks[p].meas[m];
                for (int r = 0; r < mg->num_rows; ++r) {
                    if (r > 0) buf_push(out_notes, '\n');
                    buf_append(out_notes, mg->lines_buf + (size_t)r * (size_t)num_cols, (size_t)num_cols);
                }
            } else {
                for (int r = 0; r < 4; ++r) {
                    if (r > 0) buf_push(out_notes, '\n');
                    buf_append(out_notes, empty_row, (size_t)num_cols);
                }
            }
        }
    }
    buf_push(out_notes, '\n');

    for (int p = 0; p < 5; ++p) {
        for (int m = 0; m < tracks[p].count; ++m) free(tracks[p].meas[m].lines_buf);
        free(tracks[p].meas);
    }

    *out_num_cols = num_cols;
    *out_num_players = num_players;
}

static int convert_ssc_to_av(const char* src, size_t src_len, Buf* out) {
    if (src_len >= 3 && (unsigned char)src[0] == 0xEF &&
        (unsigned char)src[1] == 0xBB && (unsigned char)src[2] == 0xBF) {
        src += 3;
        src_len -= 3;
    }

    const char* first_nd = ci_strstr_n(src, src_len, "#NOTEDATA:");
    if (!first_nd) return 0;

    buf_init(out, src_len + 4096);
    buf_append(out, src, (size_t)(first_nd - src));

    int any_modified = 0;
    const char* cur = first_nd;
    const char* end = src + src_len;

    while (cur < end) {
        const char* after_nd = cur + 10;
        const char* next_nd = ci_strstr_n(after_nd, (size_t)(end - after_nd), "#NOTEDATA:");
        const char* blk_end = next_nd ? next_nd : end;
        size_t blk_len = (size_t)(blk_end - cur);

        size_t tag_off = 0, body_off = 0, semi_off = 0;
        if (!find_notes_tag(cur, blk_len, &tag_off, &body_off, &semi_off)) {
            buf_append(out, cur, blk_len);
            cur = blk_end;
            continue;
        }

        char stepstype[64] = {0};
        char players_str[32] = {0};
        extract_tag_value(cur, tag_off, "#STEPSTYPE:", stepstype, sizeof(stepstype));
        int has_players_tag = extract_tag_value(cur, tag_off, "#PLAYERS:", players_str, sizeof(players_str));
        int declared_players = (has_players_tag && players_str[0]) ? atoi(players_str) : 1;
        if (declared_players < 1) declared_players = 1;
        if (declared_players > 5) declared_players = 5;

        int detected_cols = 0;
        if (!notes_need_conversion(cur + body_off, semi_off - body_off, stepstype, &detected_cols)) {
            buf_append(out, cur, blk_len);
            cur = blk_end;
            continue;
        }

        int is_routine_style = (ci_strncmp(stepstype, "pump-routine", 13) == 0);
        int is_coop_style = (declared_players >= 2) ||
                            (ci_strncmp(stepstype, "pump-double-p", 14) == 0) ||
                            is_routine_style;
        int max_players_allowed = 1;
        if (has_players_tag) {
            max_players_allowed = declared_players;
        } else if (is_routine_style || ci_strncmp(stepstype, "pump-double-p", 14) == 0) {
            max_players_allowed = 5;
        }
        int allow_alpha = (max_players_allowed >= 2) && is_coop_style;

        int mod_v = 0, mod_h = 0, mod_s = 0;
        count_pipe_modifiers(cur + body_off, semi_off - body_off, &mod_v, &mod_h, &mod_s);

        Buf conv_notes;
        buf_init(&conv_notes, (semi_off - body_off) + 1024);
        int num_cols = 0, num_players = 1;
        convert_notes_body(cur + body_off, semi_off - body_off, declared_players,
                           max_players_allowed, allow_alpha, &conv_notes,
                           &num_cols, &num_players);

        const char* new_style = NULL;
        if (num_cols == 5 && ci_strncmp(stepstype, "pump-double-p", 14) == 0) {
            new_style = "pump-single-p";
        } else if (num_cols == 10 && num_players > 1) {
            if (ci_strncmp(stepstype, "pump-double", 12) == 0 ||
                ci_strncmp(stepstype, "pump-couple", 12) == 0 ||
                stepstype[0] == '\0') {
                new_style = "pump-double-p";
            } else if (ci_strncmp(stepstype, "pump-routine", 13) == 0 && num_players > 2) {
                new_style = "pump-double-p";
            }
        }

        size_t out_hdr_start = out->len;
        if (new_style) {
            const char* st_pos = ci_strstr_n(cur, tag_off, "#STEPSTYPE:");
            if (st_pos) {
                const char* st_semi = (const char*)memchr(st_pos, ';', tag_off - (size_t)(st_pos - cur));
                if (st_semi) {
                    buf_append(out, cur, (size_t)(st_pos - cur));
                    buf_append_cstr(out, "#STEPSTYPE:");
                    buf_append_cstr(out, new_style);
                    buf_push(out, ';');
                    buf_append(out, st_semi + 1, tag_off - (size_t)(st_semi + 1 - cur));
                } else {
                    buf_append(out, cur, tag_off);
                }
            } else {
                buf_append(out, cur, tag_off);
            }
        } else {
            buf_append(out, cur, tag_off);
        }

        /* Annotate #DESCRIPTION with per-note visibility modifier counts (V=Vanish H=Hidden S=Sudden) */
        if (mod_v || mod_h || mod_s) {
            size_t hdr_written = out->len - out_hdr_start;
            const char* dp = ci_strstr_n(out->data + out_hdr_start, hdr_written, "#DESCRIPTION:");
            if (dp) {
                const char* ds = (const char*)memchr(dp, ';', hdr_written - (size_t)(dp - (out->data + out_hdr_start)));
                if (ds) {
                    char suffix[128];
                    int sp = 0;
                    sp += snprintf(suffix + sp, sizeof(suffix) - sp, " [GFX:");
                    if (mod_v) sp += snprintf(suffix + sp, sizeof(suffix) - sp, " V%d", mod_v);
                    if (mod_h) sp += snprintf(suffix + sp, sizeof(suffix) - sp, " H%d", mod_h);
                    if (mod_s) sp += snprintf(suffix + sp, sizeof(suffix) - sp, " S%d", mod_s);
                    snprintf(suffix + sp, sizeof(suffix) - sp, "]");
                    size_t suf_len = strlen(suffix);
                    size_t ins = (size_t)(ds - out->data);
                    buf_reserve(out, suf_len);
                    memmove(out->data + ins + suf_len, out->data + ins, out->len - ins);
                    memcpy(out->data + ins, suffix, suf_len);
                    out->len += suf_len;
                    out->data[out->len] = '\0';
                }
            }
        }

        buf_append(out, cur + tag_off, body_off - tag_off);
        buf_push(out, '\n');
        buf_append(out, conv_notes.data, conv_notes.len);
        buf_append(out, cur + semi_off, blk_len - semi_off);
        buf_free(&conv_notes);
        any_modified = 1;
        cur = blk_end;
    }

    if (!any_modified) {
        buf_free(out);
        return 0;
    }
    return 1;
}

/* =========================================================================
 * Temp-file registry + MSVCP140 _Fiopen / UCRT fopen / fclose hooks
 * ========================================================================= */
typedef FILE* (*fiopen_w_fn)(const wchar_t*, int, int);
typedef FILE* (*fiopen_a_fn)(const char*, int, int);
typedef FILE* (*fopen_fn)(const char*, const char*);
typedef int   (*fopen_s_fn)(FILE**, const char*, const char*);
typedef int   (*fclose_fn)(FILE*);

static fiopen_w_fn orig_fiopen_w = NULL;
static fiopen_a_fn orig_fiopen_a = NULL;
static fopen_fn    orig_fopen    = NULL;
static fopen_s_fn  orig_fopen_s  = NULL;
static fclose_fn   orig_fclose   = NULL;

typedef struct {
    FILE* fp;
    wchar_t path[MAX_PATH];
} TempEntry;

static TempEntry g_temps[64];
static CRITICAL_SECTION g_temp_cs;

static void register_temp(FILE* fp, const wchar_t* path) {
    if (!fp) return;
    EnterCriticalSection(&g_temp_cs);
    for (int i = 0; i < 64; ++i) {
        if (!g_temps[i].fp) {
            g_temps[i].fp = fp;
            wcsncpy(g_temps[i].path, path, MAX_PATH - 1);
            g_temps[i].path[MAX_PATH - 1] = L'\0';
            break;
        }
    }
    LeaveCriticalSection(&g_temp_cs);
}

/* =========================================================================
 * PumpSanity / StepF2 Gimmick Metadata Store (Vanish/Hidden/Sudden & ATTACKS)
 * Parsed on every .ssc / .sm load so Ctrl+Shift+P Preview renders real
 * in-game visuals while the left Editor stays clean and editable.
 * ========================================================================= */
enum {
    NMOD_NONE   = 0,
    NMOD_VANISH = 1,
    NMOD_HIDDEN = 2,
    NMOD_SUDDEN = 3,
    NMOD_FLASH  = 4
};

enum {
    ATK_REVERSE = 0,
    ATK_HIDDEN,
    ATK_SUDDEN,
    ATK_STEALTH,
    ATK_BLINK,
    ATK_BEAT,
    ATK_DRUNK,
    ATK_TIPSY,
    ATK_WAVE,
    ATK_BOOST,
    ATK_BRAKE,
    ATK_BOOMERANG,
    ATK_FLIP,
    ATK_INVERT,
    ATK_CROSS,
    ATK_MINI,
    ATK_DIZZY,
    ATK_COUNT
};

typedef struct {
    int row;
    uint8_t col;
    uint8_t mod;
    uint8_t is_fake;
    uint8_t pad;
} NoteModEntry;

typedef struct {
    double start_t;
    double end_t;
    uint32_t mask;
    uint32_t clear_all;
    float vals[ATK_COUNT];
} AttackEvent;

typedef struct {
    NoteModEntry* mods;
    int num_mods;
    int cap_mods;
    AttackEvent* attacks;
    int num_attacks;
    int cap_attacks;
} ChartGimmick;

typedef struct {
    float vals[ATK_COUNT];
    int has_any;
} ActiveMods;

#define MAX_GIMMICK_CHARTS 64

static CRITICAL_SECTION g_gimmick_cs;
static AttackEvent* g_song_attacks = NULL;
static int g_num_song_attacks = 0;
static int g_cap_song_attacks = 0;
static ChartGimmick g_chart_gimmicks[MAX_GIMMICK_CHARTS];
static int g_num_chart_gimmicks = 0;

static void gimmick_clear_all_unlocked(void) {
    free(g_song_attacks);
    g_song_attacks = NULL;
    g_num_song_attacks = g_cap_song_attacks = 0;
    for (int i = 0; i < MAX_GIMMICK_CHARTS; ++i) {
        free(g_chart_gimmicks[i].mods);
        free(g_chart_gimmicks[i].attacks);
        memset(&g_chart_gimmicks[i], 0, sizeof(ChartGimmick));
    }
    g_num_chart_gimmicks = 0;
}

static void gimmick_push_mod(ChartGimmick* cg, int row, int col, uint8_t mod, uint8_t is_fake) {
    if (!mod && !is_fake) return;
    if (col < 0 || col >= 32) return;
    if (cg->num_mods >= cg->cap_mods) {
        int nc = cg->cap_mods ? cg->cap_mods * 2 : 128;
        NoteModEntry* nb = (NoteModEntry*)realloc(cg->mods, (size_t)nc * sizeof(NoteModEntry));
        if (!nb) return;
        cg->mods = nb;
        cg->cap_mods = nc;
    }
    cg->mods[cg->num_mods].row = row;
    cg->mods[cg->num_mods].col = (uint8_t)col;
    cg->mods[cg->num_mods].mod = mod;
    cg->mods[cg->num_mods].is_fake = is_fake;
    cg->mods[cg->num_mods].pad = 0;
    cg->num_mods++;
}

static void gimmick_push_attack(AttackEvent** arr, int* count, int* cap, const AttackEvent* ev) {
    if (*count >= *cap) {
        int nc = (*cap) ? (*cap) * 2 : 32;
        AttackEvent* nb = (AttackEvent*)realloc(*arr, (size_t)nc * sizeof(AttackEvent));
        if (!nb) return;
        *arr = nb;
        *cap = nc;
    }
    (*arr)[(*count)++] = *ev;
}

static int cmp_note_mod_entry(const void* a, const void* b) {
    const NoteModEntry* ma = (const NoteModEntry*)a;
    const NoteModEntry* mb = (const NoteModEntry*)b;
    if (ma->row != mb->row) return (ma->row < mb->row) ? -1 : 1;
    if (ma->col != mb->col) return (ma->col < mb->col) ? -1 : 1;
    return 0;
}

static int ci_eq_n(const char* s, size_t len, const char* lit) {
    size_t l = strlen(lit);
    return (len == l && ci_strncmp(s, lit, l) == 0);
}

static void parse_attack_mod_token(const char* s, size_t len, AttackEvent* ev) {
    while (len && isspace((unsigned char)*s)) { ++s; --len; }
    while (len && isspace((unsigned char)s[len - 1])) { --len; }
    if (!len) return;

    /* Strip optional approach rate prefix "*<rate>" (e.g. "*10 50% stealth") */
    if (*s == '*') {
        ++s; --len;
        while (len && !isspace((unsigned char)*s)) { ++s; --len; }
        while (len && isspace((unsigned char)*s)) { ++s; --len; }
        if (!len) return;
    }

    float val = 1.0f;
    if (len >= 3 && ci_strncmp(s, "no ", 3) == 0) {
        val = 0.0f;
        s += 3; len -= 3;
        while (len && isspace((unsigned char)*s)) { ++s; --len; }
    } else if (*s == '-' || *s == '+' || isdigit((unsigned char)*s) || *s == '.') {
        char numbuf[32];
        size_t ni = 0;
        while (ni + 1 < sizeof(numbuf) && ni < len &&
               (s[ni] == '-' || s[ni] == '+' || s[ni] == '.' || isdigit((unsigned char)s[ni]))) {
            numbuf[ni] = s[ni];
            ++ni;
        }
        numbuf[ni] = '\0';
        if (ni > 0 && ni < len && s[ni] == '%') {
            val = (float)atof(numbuf) / 100.0f;
            s += ni + 1; len -= ni + 1;
            while (len && isspace((unsigned char)*s)) { ++s; --len; }
        }
    }
    if (!len) return;

    int idx = -1;
    if (ci_eq_n(s, len, "clearall")) {
        ev->clear_all = 1;
        return;
    } else if (ci_eq_n(s, len, "reverse"))   idx = ATK_REVERSE;
    else if (ci_eq_n(s, len, "hidden"))      idx = ATK_HIDDEN;
    else if (ci_eq_n(s, len, "vanish"))      idx = ATK_HIDDEN;
    else if (ci_eq_n(s, len, "sudden"))      idx = ATK_SUDDEN;
    else if (ci_eq_n(s, len, "stealth"))     idx = ATK_STEALTH;
    else if (ci_eq_n(s, len, "blink"))       idx = ATK_BLINK;
    else if (ci_eq_n(s, len, "beat"))        idx = ATK_BEAT;
    else if (ci_eq_n(s, len, "drunk"))       idx = ATK_DRUNK;
    else if (ci_eq_n(s, len, "tipsy"))       idx = ATK_TIPSY;
    else if (ci_eq_n(s, len, "wave") || ci_eq_n(s, len, "expand")) idx = ATK_WAVE;
    else if (ci_eq_n(s, len, "boost"))       idx = ATK_BOOST;
    else if (ci_eq_n(s, len, "brake"))       idx = ATK_BRAKE;
    else if (ci_eq_n(s, len, "boomerang"))   idx = ATK_BOOMERANG;
    else if (ci_eq_n(s, len, "flip"))        idx = ATK_FLIP;
    else if (ci_eq_n(s, len, "invert"))      idx = ATK_INVERT;
    else if (ci_eq_n(s, len, "cross"))       idx = ATK_CROSS;
    else if (ci_eq_n(s, len, "mini") || ci_eq_n(s, len, "tiny")) idx = ATK_MINI;
    else if (ci_eq_n(s, len, "dizzy"))       idx = ATK_DIZZY;

    if (idx >= 0) {
        ev->mask |= (1u << idx);
        ev->vals[idx] = val;
    }
}

static void parse_attacks_block(const char* blk, size_t blk_len,
                                AttackEvent** out_arr, int* out_cnt, int* out_cap) {
    const char* p = blk;
    const char* end = blk + blk_len;
    while (p < end) {
        const char* tag = ci_strstr_n(p, (size_t)(end - p), "#ATTACKS:");
        if (!tag) break;
        const char* body = tag + 9;
        const char* semi = (const char*)memchr(body, ';', (size_t)(end - body));
        if (!semi) break;

        double cur_time = 0.0, cur_len = 0.0, cur_end = -1.0;
        int has_time = 0;

        const char* tok = body;
        while (tok < semi) {
            const char* colon = (const char*)memchr(tok, ':', (size_t)(semi - tok));
            const char* tend = colon ? colon : semi;
            const char* ts = tok;
            size_t tlen = (size_t)(tend - tok);
            while (tlen && isspace((unsigned char)*ts)) { ++ts; --tlen; }
            while (tlen && isspace((unsigned char)ts[tlen - 1])) { --tlen; }

            if (tlen >= 5 && ci_strncmp(ts, "TIME=", 5) == 0) {
                char nb[64];
                size_t nl = tlen - 5; if (nl >= sizeof(nb)) nl = sizeof(nb) - 1;
                memcpy(nb, ts + 5, nl); nb[nl] = '\0';
                cur_time = atof(nb);
                cur_len = 0.0;
                cur_end = -1.0;
                has_time = 1;
            } else if (tlen >= 4 && ci_strncmp(ts, "LEN=", 4) == 0) {
                char nb[64];
                size_t nl = tlen - 4; if (nl >= sizeof(nb)) nl = sizeof(nb) - 1;
                memcpy(nb, ts + 4, nl); nb[nl] = '\0';
                cur_len = atof(nb);
            } else if (tlen >= 4 && ci_strncmp(ts, "END=", 4) == 0) {
                char nb[64];
                size_t nl = tlen - 4; if (nl >= sizeof(nb)) nl = sizeof(nb) - 1;
                memcpy(nb, ts + 4, nl); nb[nl] = '\0';
                cur_end = atof(nb);
            } else if (tlen >= 5 && ci_strncmp(ts, "MODS=", 5) == 0 && has_time) {
                AttackEvent ev;
                memset(&ev, 0, sizeof(ev));
                ev.start_t = cur_time;
                ev.end_t = (cur_end >= cur_time) ? cur_end : (cur_time + cur_len);
                if (ev.end_t < ev.start_t) ev.end_t = ev.start_t;

                const char* mp = ts + 5;
                const char* mend = ts + tlen;
                while (mp < mend) {
                    const char* comma = (const char*)memchr(mp, ',', (size_t)(mend - mp));
                    const char* item_end = comma ? comma : mend;
                    parse_attack_mod_token(mp, (size_t)(item_end - mp), &ev);
                    mp = comma ? (comma + 1) : mend;
                }
                if (ev.mask != 0 || ev.clear_all) {
                    gimmick_push_attack(out_arr, out_cnt, out_cap, &ev);
                }
            }
            tok = colon ? (colon + 1) : semi;
        }
        p = semi + 1;
    }
}

static void parse_chart_note_mods(const char* notes, size_t len, ChartGimmick* cg) {
    if (!memchr(notes, '{', len)) return;

    const char* cur = notes;
    const char* end = notes + len;
    while (cur <= end) {
        const char* amp = (const char*)memchr(cur, '&', (size_t)(end - cur));
        const char* pe = amp ? amp : end;

        int m_idx = 0;
        const char* mstart = cur;
        while (mstart <= pe) {
            const char* comma = (const char*)memchr(mstart, ',', (size_t)(pe - mstart));
            const char* mend = comma ? comma : pe;

            Slice rows[1024];
            int rcount = 0;
            const char* lp = mstart;
            while (lp < mend && rcount < 1024) {
                const char* nl = (const char*)memchr(lp, '\n', (size_t)(mend - lp));
                size_t llen = nl ? (size_t)(nl - lp) : (size_t)(mend - lp);
                const char* st;
                size_t slen = trim_note_line(lp, llen, &st);
                if (slen > 0) {
                    rows[rcount].ptr = st;
                    rows[rcount].len = slen;
                    ++rcount;
                }
                lp = nl ? (nl + 1) : mend;
            }

            if (rcount > 0) {
                for (int r = 0; r < rcount; ++r) {
                    const char* line = rows[r].ptr;
                    size_t llen = rows[r].len;
                    if (!memchr(line, '{', llen)) continue;

                    int row_tick = m_idx * 192 + (r * 192 + rcount / 2) / rcount;
                    int col = 0;
                    size_t i = 0;
                    while (i < llen && col < 32) {
                        char ch = line[i];
                        if (ch == '{') {
                            size_t start = i + 1;
                            int depth = 1;
                            size_t j = start;
                            while (j < llen && depth > 0) {
                                if (line[j] == '{') ++depth;
                                else if (line[j] == '}') --depth;
                                ++j;
                            }
                            size_t inner_end = (depth == 0) ? (j - 1) : j;
                            const char* inner = line + start;
                            size_t ilen = (inner_end > start) ? (inner_end - start) : 0;
                            i = j;

                            while (ilen > 0 && inner[0] == '{') { ++inner; --ilen; }
                            const char* pipe1 = (const char*)memchr(inner, '|', ilen);
                            if (pipe1) {
                                size_t rem1 = (size_t)((inner + ilen) - (pipe1 + 1));
                                uint8_t mod = NMOD_NONE;
                                uint8_t is_fake = 0;
                                if (rem1 >= 1) {
                                    char mc = pipe1[1];
                                    if (mc == 'v' || mc == 'V') mod = NMOD_VANISH;
                                    else if (mc == 'h' || mc == 'H') mod = NMOD_HIDDEN;
                                    else if (mc == 's' || mc == 'S') mod = NMOD_SUDDEN;
                                    else if (mc == 'f' || mc == 'F') mod = NMOD_FLASH;
                                }
                                const char* pipe2 = (const char*)memchr(pipe1 + 1, '|', rem1);
                                if (pipe2 && (pipe2 + 1) < (inner + ilen)) {
                                    if (pipe2[1] == '1') is_fake = 1;
                                }
                                gimmick_push_mod(cg, row_tick, col, mod, is_fake);
                            }
                            ++col;
                        } else if (ch == '[') {
                            size_t j = i + 1;
                            while (j < llen && line[j] != ']') ++j;
                            i = (j < llen) ? (j + 1) : llen;
                        } else if (!isspace((unsigned char)ch)) {
                            ++col;
                            ++i;
                        } else {
                            ++i;
                        }
                    }
                }
            }

            ++m_idx;
            if (!comma) break;
            mstart = comma + 1;
        }
        if (!amp) break;
        cur = amp + 1;
    }

    if (cg->num_mods > 1) {
        qsort(cg->mods, (size_t)cg->num_mods, sizeof(NoteModEntry), cmp_note_mod_entry);
    }
}

static void gimmick_load_from_simfile(const char* src, size_t src_len) {
    if (src_len >= 3 && (unsigned char)src[0] == 0xEF &&
        (unsigned char)src[1] == 0xBB && (unsigned char)src[2] == 0xBF) {
        src += 3;
        src_len -= 3;
    }

    EnterCriticalSection(&g_gimmick_cs);
    gimmick_clear_all_unlocked();

    const char* first_nd = ci_strstr_n(src, src_len, "#NOTEDATA:");
    if (!first_nd) {
        /* .sm file or header-only file: parse song-level #ATTACKS: */
        parse_attacks_block(src, src_len, &g_song_attacks, &g_num_song_attacks, &g_cap_song_attacks);
        LeaveCriticalSection(&g_gimmick_cs);
        return;
    }

    parse_attacks_block(src, (size_t)(first_nd - src),
                        &g_song_attacks, &g_num_song_attacks, &g_cap_song_attacks);

    const char* cur = first_nd;
    const char* end = src + src_len;
    int ci = 0;
    while (cur < end && ci < MAX_GIMMICK_CHARTS) {
        const char* after_nd = cur + 10;
        const char* next_nd = ci_strstr_n(after_nd, (size_t)(end - after_nd), "#NOTEDATA:");
        const char* blk_end = next_nd ? next_nd : end;
        size_t blk_len = (size_t)(blk_end - cur);

        ChartGimmick* cg = &g_chart_gimmicks[ci];
        parse_attacks_block(cur, blk_len, &cg->attacks, &cg->num_attacks, &cg->cap_attacks);

        size_t tag_off = 0, body_off = 0, semi_off = 0;
        if (find_notes_tag(cur, blk_len, &tag_off, &body_off, &semi_off)) {
            parse_chart_note_mods(cur + body_off, semi_off - body_off, cg);
        }

        ++ci;
        cur = blk_end;
    }
    g_num_chart_gimmicks = ci;
    LeaveCriticalSection(&g_gimmick_cs);
}

static uint8_t gimmick_lookup_note_mod(const ChartGimmick* cg, int row, int col, uint8_t* out_fake) {
    if (out_fake) *out_fake = 0;
    if (!cg || !cg->mods || cg->num_mods <= 0) return NMOD_NONE;

    /* Binary search for first entry with entry.row >= row - 1 */
    int lo = 0, hi = cg->num_mods;
    int target = row - 1;
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        if (cg->mods[mid].row < target) lo = mid + 1;
        else hi = mid;
    }
    for (int i = lo; i < cg->num_mods && cg->mods[i].row <= row + 1; ++i) {
        if ((int)cg->mods[i].col == col) {
            if (out_fake) *out_fake = cg->mods[i].is_fake;
            return cg->mods[i].mod;
        }
    }
    return NMOD_NONE;
}

static void apply_attack_list(const AttackEvent* arr, int count, double time, ActiveMods* out) {
    for (int i = 0; i < count; ++i) {
        const AttackEvent* ev = &arr[i];
        if (time < ev->start_t || time > ev->end_t) continue;
        if (ev->clear_all) {
            memset(out->vals, 0, sizeof(out->vals));
        }
        uint32_t m = ev->mask;
        for (int k = 0; k < ATK_COUNT; ++k) {
            if (m & (1u << k)) {
                out->vals[k] = ev->vals[k];
            }
        }
    }
}

static void gimmick_eval_active_mods(int chart_idx, double time, ActiveMods* out) {
    memset(out, 0, sizeof(*out));
    apply_attack_list(g_song_attacks, g_num_song_attacks, time, out);
    if (chart_idx >= 0 && chart_idx < g_num_chart_gimmicks) {
        apply_attack_list(g_chart_gimmicks[chart_idx].attacks,
                          g_chart_gimmicks[chart_idx].num_attacks, time, out);
    }
    for (int k = 0; k < ATK_COUNT; ++k) {
        if (fabsf(out->vals[k]) > 0.001f) {
            out->has_any = 1;
            break;
        }
    }
}

static int ends_with_ssc_w(const wchar_t* p) {
    if (!p) return 0;
    size_t len = wcslen(p);
    return (len >= 4 && _wcsicmp(p + len - 4, L".ssc") == 0);
}

static int ends_with_sm_w(const wchar_t* p) {
    if (!p) return 0;
    size_t len = wcslen(p);
    return (len >= 3 && _wcsicmp(p + len - 3, L".sm") == 0);
}

static int make_converted_temp_ssc(const wchar_t* orig_path, wchar_t* out_tfile) {
    int is_ssc = ends_with_ssc_w(orig_path);
    int is_sm  = (!is_ssc) && ends_with_sm_w(orig_path);
    if (!orig_path || (!is_ssc && !is_sm)) return 0;

    HANDLE hf = CreateFileW(orig_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) return 0;

    LARGE_INTEGER sz;
    if (!GetFileSizeEx(hf, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 32 * 1024 * 1024) {
        CloseHandle(hf);
        return 0;
    }

    size_t fsz = (size_t)sz.QuadPart;
    char* raw = (char*)malloc(fsz + 1);
    if (!raw) {
        CloseHandle(hf);
        return 0;
    }
    DWORD got = 0;
    BOOL ok = ReadFile(hf, raw, (DWORD)fsz, &got, NULL);
    CloseHandle(hf);
    if (!ok || got == 0) {
        free(raw);
        return 0;
    }
    raw[got] = '\0';

    /* Always extract Vanish/Hidden/Sudden and #ATTACKS: metadata for Game Preview */
    gimmick_load_from_simfile(raw, got);

    if (!is_ssc) {
        free(raw);
        return 0;
    }

    Buf out;
    int modified = convert_ssc_to_av(raw, got, &out);
    free(raw);
    if (!modified) return 0;

    wchar_t tdir[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, tdir) || !GetTempFileNameW(tdir, L"avc", 0, out_tfile)) {
        buf_free(&out);
        return 0;
    }

    HANDLE ht = CreateFileW(out_tfile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (ht == INVALID_HANDLE_VALUE) {
        buf_free(&out);
        DeleteFileW(out_tfile);
        return 0;
    }
    DWORD written = 0;
    WriteFile(ht, out.data, (DWORD)out.len, &written, NULL);
    CloseHandle(ht);
    buf_free(&out);
    return 1;
}

static FILE* hook_fiopen_w(const wchar_t* path, int mode, int prot) {
    /* std::ios_base::in = 1, out = 2 */
    if ((mode & 0x03) == 0x01) {
        wchar_t tfile[MAX_PATH];
        if (make_converted_temp_ssc(path, tfile)) {
            FILE* fp = orig_fiopen_w(tfile, mode, prot);
            if (fp) { register_temp(fp, tfile); return fp; }
            DeleteFileW(tfile);
        }
    }
    return orig_fiopen_w(path, mode, prot);
}

static int ends_with_simfile_a(const char* path) {
    if (!path) return 0;
    size_t len = strlen(path);
    return (len >= 4 && _stricmp(path + len - 4, ".ssc") == 0) ||
           (len >= 3 && _stricmp(path + len - 3, ".sm") == 0);
}

static FILE* hook_fiopen_a(const char* path, int mode, int prot) {
    if (path && (mode & 0x03) == 0x01) {
        if (ends_with_simfile_a(path)) {
            wchar_t wpath[MAX_PATH * 2], tfile[MAX_PATH];
            if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, MAX_PATH * 2) > 0 ||
                MultiByteToWideChar(CP_ACP, 0, path, -1, wpath, MAX_PATH * 2) > 0) {
                if (make_converted_temp_ssc(wpath, tfile)) {
                    FILE* fp = orig_fiopen_w ? orig_fiopen_w(tfile, mode, prot) : NULL;
                    if (fp) { register_temp(fp, tfile); return fp; }
                    DeleteFileW(tfile);
                }
            }
        }
    }
    return orig_fiopen_a(path, mode, prot);
}

static FILE* hook_fopen(const char* path, const char* mode) {
    if (path && mode && mode[0] == 'r') {
        if (ends_with_simfile_a(path)) {
            wchar_t wpath[MAX_PATH * 2], tfile[MAX_PATH];
            if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, MAX_PATH * 2) > 0 ||
                MultiByteToWideChar(CP_ACP, 0, path, -1, wpath, MAX_PATH * 2) > 0) {
                if (make_converted_temp_ssc(wpath, tfile)) {
                    char apath[MAX_PATH * 2];
                    if (WideCharToMultiByte(CP_ACP, 0, tfile, -1, apath, sizeof(apath), NULL, NULL) > 0) {
                        FILE* fp = orig_fopen(apath, mode);
                        if (fp) { register_temp(fp, tfile); return fp; }
                    }
                    DeleteFileW(tfile);
                }
            }
        }
    }
    return orig_fopen(path, mode);
}

static int hook_fopen_s(FILE** pfp, const char* path, const char* mode) {
    if (path && mode && mode[0] == 'r') {
        if (ends_with_simfile_a(path)) {
            wchar_t wpath[MAX_PATH * 2], tfile[MAX_PATH];
            if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, MAX_PATH * 2) > 0 ||
                MultiByteToWideChar(CP_ACP, 0, path, -1, wpath, MAX_PATH * 2) > 0) {
                if (make_converted_temp_ssc(wpath, tfile)) {
                    char apath[MAX_PATH * 2];
                    if (WideCharToMultiByte(CP_ACP, 0, tfile, -1, apath, sizeof(apath), NULL, NULL) > 0) {
                        int err = orig_fopen_s(pfp, apath, mode);
                        if (err == 0 && pfp && *pfp) { register_temp(*pfp, tfile); return 0; }
                    }
                    DeleteFileW(tfile);
                }
            }
        }
    }
    return orig_fopen_s(pfp, path, mode);
}

static int hook_fclose(FILE* fp) {
    wchar_t del_path[MAX_PATH] = {0};
    if (fp) {
        EnterCriticalSection(&g_temp_cs);
        for (int i = 0; i < 64; ++i) {
            if (g_temps[i].fp == fp) {
                wcsncpy(del_path, g_temps[i].path, MAX_PATH - 1);
                g_temps[i].fp = NULL;
                g_temps[i].path[0] = L'\0';
                break;
            }
        }
        LeaveCriticalSection(&g_temp_cs);
    }
    int rc = orig_fclose(fp);
    if (del_path[0]) DeleteFileW(del_path);
    return rc;
}

/* =========================================================================
 * Improved Co-op Dancing Bot hooks (ArrowVortex v1.1.0 x64)
 * ========================================================================= */
static uintptr_t g_base = 0;

typedef void* (*GetDrawPosFn)(void* dlg, int* out_xy, uint64_t col_row_packed);
typedef void  (*BatchDrawFn)(void* spr, void* batch, float x, float y, float rot, float scale, uint32_t color);

static double call_get_cursor_time(void* gView) {
    void** vt = *(void***)gView;
    double (*fn)(void*) = (double (*)(void*))vt[0x168 / 8];
    return fn(gView);
}

static const char* call_notes_begin(void* gNotes) {
    void** vt = *(void***)gNotes;
    const char* (*fn)(void*) = (const char* (*)(void*))vt[0xd0 / 8];
    return fn(gNotes);
}

static const char* call_notes_end(void* gNotes) {
    void** vt = *(void***)gNotes;
    const char* (*fn)(void*) = (const char* (*)(void*))vt[0xd8 / 8];
    return fn(gNotes);
}

static void* call_style_get(void* gStyle) {
    void** vt = *(void***)gStyle;
    void* (*fn)(void*) = (void* (*)(void*))vt[0x40 / 8];
    return fn(gStyle);
}

static int call_style_num_players(void* gStyle) {
    void** vt = *(void***)gStyle;
    int (*fn)(void*) = (int (*)(void*))vt[0x38 / 8];
    return fn(gStyle);
}

static uint32_t pack_rgba(float r, float g, float b, float a) {
    uint32_t ur = (uint32_t)(r * 255.0f + 0.5f); if (ur > 255) ur = 255;
    uint32_t ug = (uint32_t)(g * 255.0f + 0.5f); if (ug > 255) ug = 255;
    uint32_t ub = (uint32_t)(b * 255.0f + 0.5f); if (ub > 255) ub = 255;
    uint32_t ua = (uint32_t)(a * 255.0f + 0.5f); if (ua > 255) ua = 255;
    return (ua << 24) | (ub << 16) | (ug << 8) | ur;
}

/* ExpandedNote in v1.1.0 x64 (stride = 0x28):
 * +0x04: int col
 * +0x10: double time
 * +0x18: double endtime
 * +0x20: uint32_t flags0 (bit 0 = isMine, bit 3 = isFake)
 * +0x24: uint32_t flags1 (& 0xffffff = player)
 */

#define MAX_PAD_COLS  16
#define MAX_DP_STATES (MAX_PAD_COLS * 2)

typedef struct {
    double t;
    int count;
    int raw_start;
    int raw_count;
    int cols[MAX_PAD_COLS];
    double endt[MAX_PAD_COLS];
} SolverRow;

static uint8_t* s_note_foot = NULL;
static int s_note_foot_cap = 0;
static const char* s_last_nbeg = NULL;
static int s_last_ncount = -1;
static void* s_last_style = NULL;
static int s_last_footswitch = -1;
static int s_last_crossover = -1;
static uint64_t s_last_hash = 0;

static int get_style_num_cols(void* style, const char* nbeg, int ncount) {
    if (style) {
        const int* pad_cols     = *(const int**)((char*)style + 0xa8);
        const int* pad_cols_end = *(const int**)((char*)style + 0xb0);
        if (pad_cols && pad_cols_end > pad_cols) {
            int nc = (int)((pad_cols_end - pad_cols) / 2);
            if (nc > 0 && nc <= MAX_PAD_COLS) return nc;
        }
    }
    int max_c = 0;
    for (int n = 0; n < ncount; ++n) {
        const char* np = nbeg + (size_t)n * 0x28;
        int c = *(const int*)(np + 0x04);
        if (c >= 0 && c < MAX_PAD_COLS && c + 1 > max_c) max_c = c + 1;
    }
    return (max_c > 0) ? max_c : 10;
}

static void get_player_init_feet(void* style, int pn, int num_cols, int* out_l, int* out_r) {
    const int* init_feet     = style ? *(const int**)((char*)style + 0xc0) : NULL;
    const int* init_feet_end = style ? *(const int**)((char*)style + 0xc8) : NULL;
    int num_init = (init_feet && init_feet_end > init_feet) ? (int)(init_feet_end - init_feet) : 0;
    int il = 0;
    int ir = (num_cols > 1) ? (num_cols - 1) : 0;
    if (pn >= 0 && pn * 2 + 1 < num_init) {
        il = init_feet[pn * 2 + 0];
        ir = init_feet[pn * 2 + 1];
    } else if (init_feet && num_init >= 2) {
        il = init_feet[0];
        ir = init_feet[1];
    }
    if (il < 0 || il >= num_cols) il = 0;
    if (ir < 0 || ir >= num_cols) ir = (num_cols > 1) ? (num_cols - 1) : 0;
    *out_l = il;
    *out_r = ir;
}

static uint64_t hash_notes_buffer(const char* nbeg, int ncount) {
    uint64_t h = 14695981039346656037ULL;
    for (int n = 0; n < ncount; ++n) {
        const char* np = nbeg + (size_t)n * 0x28;
        uint32_t col = *(const uint32_t*)(np + 0x04);
        uint64_t t_bits = *(const uint64_t*)(np + 0x10);
        uint64_t e_bits = *(const uint64_t*)(np + 0x18);
        uint32_t f0  = *(const uint32_t*)(np + 0x20);
        uint32_t f1  = *(const uint32_t*)(np + 0x24);
        h ^= (uint64_t)col; h *= 1099511628211ULL;
        h ^= t_bits;        h *= 1099511628211ULL;
        h ^= e_bits;        h *= 1099511628211ULL;
        h ^= ((uint64_t)f0 << 32) | f1; h *= 1099511628211ULL;
    }
    return h;
}

static float calc_stance_cost(const int* pad_cols, int l_col, int r_col, int allow_crossover) {
    int lx = pad_cols[l_col * 2 + 0];
    int ly = pad_cols[l_col * 2 + 1];
    int rx = pad_cols[r_col * 2 + 0];
    int ry = pad_cols[r_col * 2 + 1];
    int dx = rx - lx;
    int adx = (dx < 0) ? -dx : dx;
    int ady = (ly > ry) ? (ly - ry) : (ry - ly);
    float cost = 0.0f;

    /* Human leg-span constraint: keep feet within 2 columns (1 pad or half-double) */
    if (adx == 3) {
        cost += 45.0f;
    } else if (adx >= 4) {
        float ex = (float)(adx - 2);
        cost += 120.0f * ex * ex;
    }

    /* Natural facing vs crossover */
    if (dx > 0) {
        /* Natural forward stance (L left of R) */
    } else if (dx == 0) {
        if (ady > 0) cost += 1.0f; /* 90-degree vertical turn */
    } else {
        int cd = -dx;
        if (allow_crossover) {
            if (cd == 1) cost += (ady > 0) ? 2.5f : 3.5f;
            else if (cd == 2) cost += 7.0f;
            else cost += 80.0f;
        } else {
            cost += 40.0f * (float)cd;
        }
    }
    return cost;
}

static int pick_companion_col(int ref_col, int foot, const int* pad_cols, int num_cols) {
    int rx = pad_cols[ref_col * 2 + 0];
    int ry = pad_cols[ref_col * 2 + 1];
    int best = ref_col;
    float best_s = 1e30f;

    for (int c = 0; c < num_cols; ++c) {
        if (c == ref_col) continue;
        int x = pad_cols[c * 2 + 0];
        int y = pad_cols[c * 2 + 1];
        int dx = x - rx;
        int adx = (dx < 0) ? -dx : dx;
        if (adx > 2) continue;

        float s = (float)(y > ry ? (y - ry) : (ry - y)) * 0.3f;
        if (foot == 0) {
            /* Left foot prefers standing to the left of right foot */
            if (dx < 0) s += (dx == -1) ? 0.0f : 0.5f;
            else if (dx == 0) s += 2.0f;
            else s += 4.0f + (float)dx;
        } else {
            /* Right foot prefers standing to the right of left foot */
            if (dx > 0) s += (dx == 1) ? 0.0f : 0.5f;
            else if (dx == 0) s += 2.0f;
            else s += 4.0f - (float)dx;
        }
        if (num_cols == 10 && ((c < 5) != (ref_col < 5))) {
            s += 1.5f; /* prefer staying on the same 5-panel pad */
        }
        if (s < best_s) {
            best_s = s;
            best = c;
        }
    }
    return best;
}

static void solve_player_viterbi(const char* nbeg, int ncount, int pn,
                                 const int* pad_cols, int num_cols,
                                 int init_l, int init_r,
                                 int allow_footswitch, int allow_crossover) {
    /* Collect playable note indices for this player */
    int p_count = 0;
    for (int n = 0; n < ncount; ++n) {
        const char* np = nbeg + (size_t)n * 0x28;
        uint32_t f0 = *(const uint32_t*)(np + 0x20);
        int player = (int)(*(const uint32_t*)(np + 0x24) & 0xffffff);
        int col = *(const int*)(np + 0x04);
        if ((f0 & 9) || player != pn || col < 0 || col >= num_cols) continue;
        ++p_count;
    }
    if (p_count <= 0) return;

    int* p_notes = (int*)malloc((size_t)p_count * sizeof(int));
    SolverRow* rows = (SolverRow*)malloc((size_t)p_count * sizeof(SolverRow));
    if (!p_notes || !rows) {
        free(p_notes);
        free(rows);
        return;
    }

    int idx = 0;
    for (int n = 0; n < ncount; ++n) {
        const char* np = nbeg + (size_t)n * 0x28;
        uint32_t f0 = *(const uint32_t*)(np + 0x20);
        int player = (int)(*(const uint32_t*)(np + 0x24) & 0xffffff);
        int col = *(const int*)(np + 0x04);
        if ((f0 & 9) || player != pn || col < 0 || col >= num_cols) continue;
        p_notes[idx++] = n;
    }

    /* Group simultaneous notes (chords/jumps) into rows */
    int R = 0;
    for (int i = 0; i < p_count; ++i) {
        const char* np = nbeg + (size_t)p_notes[i] * 0x28;
        int col = *(const int*)(np + 0x04);
        double t = *(const double*)(np + 0x10);
        double endt = *(const double*)(np + 0x18);
        if (endt < t) endt = t;

        if (R > 0 && fabs(t - rows[R - 1].t) < 0.002) {
            SolverRow* r = &rows[R - 1];
            r->raw_count++;
            int dup = -1;
            for (int k = 0; k < r->count; ++k) {
                if (r->cols[k] == col) { dup = k; break; }
            }
            if (dup >= 0) {
                if (endt > r->endt[dup]) r->endt[dup] = endt;
            } else if (r->count < MAX_PAD_COLS) {
                r->cols[r->count] = col;
                r->endt[r->count] = endt;
                r->count++;
            }
        } else {
            SolverRow* r = &rows[R++];
            r->t = t;
            r->count = 1;
            r->raw_start = i;
            r->raw_count = 1;
            r->cols[0] = col;
            r->endt[0] = endt;
        }
    }

    /* Sort columns inside each chord left-to-right by pad (x, y) */
    for (int i = 0; i < R; ++i) {
        SolverRow* r = &rows[i];
        for (int a = 1; a < r->count; ++a) {
            int kc = r->cols[a];
            double ke = r->endt[a];
            int kx = pad_cols[kc * 2 + 0];
            int ky = pad_cols[kc * 2 + 1];
            int b = a - 1;
            while (b >= 0) {
                int bx = pad_cols[r->cols[b] * 2 + 0];
                int by = pad_cols[r->cols[b] * 2 + 1];
                if (bx > kx || (bx == kx && by > ky)) {
                    r->cols[b + 1] = r->cols[b];
                    r->endt[b + 1] = r->endt[b];
                    --b;
                } else {
                    break;
                }
            }
            r->cols[b + 1] = kc;
            r->endt[b + 1] = ke;
        }
    }

    uint32_t* active_holds  = (uint32_t*)calloc((size_t)R, sizeof(uint32_t));
    uint32_t* release_holds = (uint32_t*)calloc((size_t)R, sizeof(uint32_t));
    uint8_t*  back_prev     = (uint8_t*)malloc((size_t)R * MAX_DP_STATES);
    if (!active_holds || !release_holds || !back_prev) {
        free(active_holds);
        free(release_holds);
        free(back_prev);
        free(p_notes);
        free(rows);
        return;
    }

    for (int i = 0; i < R; ++i) {
        for (int k = 0; k < rows[i].count; ++k) {
            double endt = rows[i].endt[k];
            if (endt > rows[i].t + 0.002) {
                uint32_t bit = 1u << rows[i].cols[k];
                for (int j = i + 1; j < R; ++j) {
                    double tj = rows[j].t;
                    if (tj < endt - 0.002) {
                        active_holds[j] |= bit;
                    } else if (tj <= endt + 0.002) {
                        release_holds[j] |= bit;
                        break;
                    } else {
                        break;
                    }
                }
            }
        }
    }

    int prev_l[MAX_DP_STATES], prev_r[MAX_DP_STATES], prev_last[MAX_DP_STATES];
    float prev_cost[MAX_DP_STATES];
    int prev_nstates = 1;
    prev_l[0] = init_l;
    prev_r[0] = init_r;
    prev_last[0] = 2;
    prev_cost[0] = 0.0f;
    double prev_t = rows[0].t - 1.0; /* allow clean initial placement on any pad */

    int cur_l[MAX_DP_STATES], cur_r[MAX_DP_STATES], cur_last[MAX_DP_STATES];
    float cur_cost[MAX_DP_STATES];

    for (int i = 0; i < R; ++i) {
        SolverRow* r = &rows[i];
        double dt = r->t - prev_t;
        uint32_t ah = active_holds[i];
        uint32_t rh = release_holds[i];

        int cur_nstates = (r->count == 1) ? (num_cols * 2) : ((r->count == 2) ? 2 : 1);
        for (int s = 0; s < cur_nstates; ++s) {
            cur_cost[s] = 1e30f;
            back_prev[(size_t)i * MAX_DP_STATES + s] = 0;
        }

        if (r->count == 1) {
            int c = r->cols[0];
            int tx = pad_cols[c * 2 + 0];
            int ty = pad_cols[c * 2 + 1];

            for (int s = 0; s < num_cols; ++s) {
                cur_l[s] = c; cur_r[s] = s; cur_last[s] = 0;
                cur_l[num_cols + s] = s; cur_r[num_cols + s] = c; cur_last[num_cols + s] = 1;
            }

            for (int pi = 0; pi < prev_nstates; ++pi) {
                float bc = prev_cost[pi];
                if (bc >= 1e29f) continue;
                int ol = prev_l[pi];
                int or_ = prev_r[pi];
                int olast = prev_last[pi];
                int l_locked = (ah & (1u << ol)) != 0;
                int r_locked = (ah & (1u << or_)) != 0;
                int l_rel = (rh & (1u << ol)) != 0;
                int r_rel = (rh & (1u << or_)) != 0;

                for (int foot = 0; foot < 2; ++foot) {
                    float tc = bc;
                    int nl, nr, mf, oc;
                    if (foot == 0) {
                        if (l_locked && ol != c) tc += 500.0f;
                        if (l_rel && ol != c) tc += 8.0f;
                        nl = c; nr = or_; mf = ol; oc = or_;
                    } else {
                        if (r_locked && or_ != c) tc += 500.0f;
                        if (r_rel && or_ != c) tc += 8.0f;
                        nl = ol; nr = c; mf = or_; oc = ol;
                    }

                    int same_m = (mf == c);
                    int same_o = (oc == c);
                    int is_dbl = (olast == foot);

                    if (same_o) {
                        tc += allow_footswitch ? 2.2f : 40.0f;
                    } else if (is_dbl) {
                        if (same_m) {
                            tc += allow_footswitch ? 1.2f : 0.5f;
                        } else {
                            if (dt < 0.45) tc += 22.0f;
                            else if (dt < 0.75) tc += 12.0f;
                            else tc += 2.0f;
                        }
                    }

                    int mx = pad_cols[mf * 2 + 0];
                    int my = pad_cols[mf * 2 + 1];
                    tc += 0.25f * hypotf((float)(mx - tx), (float)(my - ty));

                    if (dt >= 0.65 && ah == 0) {
                        /* After a rest/phrase gap, idle foot can walk over to stand naturally on c's pad */
                        int any_cand = 0;
                        for (int cand = 0; cand < num_cols; ++cand) {
                            if (cand == c) continue;
                            int cx = pad_cols[cand * 2 + 0];
                            int adx = (cx > tx) ? (cx - tx) : (tx - cx);
                            if (adx > 2) continue;
                            any_cand = 1;
                            int cl = (foot == 0) ? c : cand;
                            int cr = (foot == 0) ? cand : c;
                            int sidx = (foot == 0) ? cand : (num_cols + cand);
                            float rc = tc + calc_stance_cost(pad_cols, cl, cr, allow_crossover);
                            if (cand != oc) rc += 0.5f;
                            if (num_cols == 10 && ((cand < 5) != (c < 5))) rc += 0.8f;
                            if (rc < cur_cost[sidx]) {
                                cur_cost[sidx] = rc;
                                back_prev[(size_t)i * MAX_DP_STATES + sidx] = (uint8_t)pi;
                            }
                        }
                        if (!any_cand) {
                            int sidx = (foot == 0) ? nr : (num_cols + nl);
                            float rc = tc + (same_o ? 0.0f : calc_stance_cost(pad_cols, nl, nr, allow_crossover));
                            if (rc < cur_cost[sidx]) {
                                cur_cost[sidx] = rc;
                                back_prev[(size_t)i * MAX_DP_STATES + sidx] = (uint8_t)pi;
                            }
                        }
                    } else {
                        int sidx = (foot == 0) ? nr : (num_cols + nl);
                        float rc = tc + (same_o ? 0.0f : calc_stance_cost(pad_cols, nl, nr, allow_crossover));
                        if (rc < cur_cost[sidx]) {
                            cur_cost[sidx] = rc;
                            back_prev[(size_t)i * MAX_DP_STATES + sidx] = (uint8_t)pi;
                        }
                    }
                }
            }
        } else if (r->count == 2) {
            int c0 = r->cols[0];
            int c1 = r->cols[1];
            cur_l[0] = c0; cur_r[0] = c1; cur_last[0] = 2;
            cur_l[1] = c1; cur_r[1] = c0; cur_last[1] = 2;

            for (int pi = 0; pi < prev_nstates; ++pi) {
                float bc = prev_cost[pi];
                if (bc >= 1e29f) continue;
                int ol = prev_l[pi];
                int or_ = prev_r[pi];
                int l_locked = (ah & (1u << ol)) != 0;
                int r_locked = (ah & (1u << or_)) != 0;

                for (int sidx = 0; sidx < 2; ++sidx) {
                    int nl = cur_l[sidx];
                    int nr = cur_r[sidx];
                    float tc = bc;
                    if (l_locked && nl != ol) tc += 500.0f;
                    if (r_locked && nr != or_) tc += 500.0f;
                    tc += calc_stance_cost(pad_cols, nl, nr, allow_crossover);
                    tc += 0.2f * (hypotf((float)(pad_cols[ol * 2] - pad_cols[nl * 2]),
                                         (float)(pad_cols[ol * 2 + 1] - pad_cols[nl * 2 + 1])) +
                                  hypotf((float)(pad_cols[or_ * 2] - pad_cols[nr * 2]),
                                         (float)(pad_cols[or_ * 2 + 1] - pad_cols[nr * 2 + 1])));
                    if (tc < cur_cost[sidx]) {
                        cur_cost[sidx] = tc;
                        back_prev[(size_t)i * MAX_DP_STATES + sidx] = (uint8_t)pi;
                    }
                }
            }
        } else {
            /* 3+ simultaneous notes (bracket / hands) */
            int cl = r->cols[0];
            int cr = r->cols[r->count - 1];
            cur_l[0] = cl; cur_r[0] = cr; cur_last[0] = 2;
            float sc = calc_stance_cost(pad_cols, cl, cr, allow_crossover);
            for (int pi = 0; pi < prev_nstates; ++pi) {
                float tc = prev_cost[pi] + sc;
                if (tc < cur_cost[0]) {
                    cur_cost[0] = tc;
                    back_prev[(size_t)i * MAX_DP_STATES + 0] = (uint8_t)pi;
                }
            }
        }

        prev_nstates = cur_nstates;
        for (int s = 0; s < cur_nstates; ++s) {
            prev_l[s] = cur_l[s];
            prev_r[s] = cur_r[s];
            prev_last[s] = cur_last[s];
            prev_cost[s] = cur_cost[s];
        }
        prev_t = r->t;
    }

    /* Backtrack optimal foot sequence */
    int best_s = 0;
    float best_c = prev_cost[0];
    for (int s = 1; s < prev_nstates; ++s) {
        if (prev_cost[s] < best_c) {
            best_c = prev_cost[s];
            best_s = s;
        }
    }

    int sidx = best_s;
    for (int i = R - 1; i >= 0; --i) {
        SolverRow* r = &rows[i];
        uint8_t col_foot[MAX_PAD_COLS];
        memset(col_foot, 0, sizeof(col_foot));
        if (r->count == 1) {
            col_foot[r->cols[0]] = (sidx < num_cols) ? 0 : 1;
        } else if (r->count == 2) {
            if (sidx == 0) {
                col_foot[r->cols[0]] = 0;
                col_foot[r->cols[1]] = 1;
            } else {
                col_foot[r->cols[0]] = 1;
                col_foot[r->cols[1]] = 0;
            }
        } else {
            int mid = r->count / 2;
            for (int k = 0; k < r->count; ++k) {
                col_foot[r->cols[k]] = (k < mid) ? 0 : 1;
            }
        }

        for (int k = 0; k < r->raw_count; ++k) {
            int ni = p_notes[r->raw_start + k];
            const char* np = nbeg + (size_t)ni * 0x28;
            int c = *(const int*)(np + 0x04);
            if (c >= 0 && c < MAX_PAD_COLS) {
                s_note_foot[ni] = col_foot[c];
            }
        }
        sidx = back_prev[(size_t)i * MAX_DP_STATES + sidx];
    }

    free(active_holds);
    free(release_holds);
    free(back_prev);
    free(p_notes);
    free(rows);
}

static void update_coop_solver_if_needed(const char* nbeg, int ncount, void* style, int num_players,
                                         int allow_footswitch, int allow_crossover) {
    if (!nbeg || ncount <= 0 || !style) return;

    uint64_t nhash = hash_notes_buffer(nbeg, ncount);
    if (nbeg == s_last_nbeg && ncount == s_last_ncount && style == s_last_style &&
        allow_footswitch == s_last_footswitch && allow_crossover == s_last_crossover &&
        nhash == s_last_hash) {
        return;
    }

    if (ncount > s_note_foot_cap) {
        int ncap = s_note_foot_cap ? s_note_foot_cap * 2 : 4096;
        while (ncap < ncount) ncap *= 2;
        uint8_t* nbuf = (uint8_t*)realloc(s_note_foot, (size_t)ncap);
        if (!nbuf) return;
        s_note_foot = nbuf;
        s_note_foot_cap = ncap;
    }
    memset(s_note_foot, 0, (size_t)ncount);

    s_last_nbeg = nbeg;
    s_last_ncount = ncount;
    s_last_style = style;
    s_last_footswitch = allow_footswitch;
    s_last_crossover = allow_crossover;
    s_last_hash = nhash;

    const int* pad_cols = *(const int**)((char*)style + 0xa8);
    if (!pad_cols) return;
    int num_cols = get_style_num_cols(style, nbeg, ncount);
    if (num_players < 1) num_players = 1;
    if (num_players > 16) num_players = 16;

    for (int p = 0; p < num_players; ++p) {
        int il = 0, ir = 0;
        get_player_init_feet(style, p, num_cols, &il, &ir);
        solve_player_viterbi(nbeg, ncount, p, pad_cols, num_cols, il, ir,
                             allow_footswitch, allow_crossover);
    }
}

static void Hook_GetFeetPositions(void* dlg, float* out, int pn) {
    void* gStyle = *(void**)(g_base + 0x146daf8);
    void* gNotes = *(void**)(g_base + 0x146daf0);
    void* gView  = *(void**)(g_base + 0x146da48);
    GetDrawPosFn get_draw_pos = (GetDrawPosFn)(g_base + 0x32a030);

    void* style = call_style_get(gStyle);
    const int* pad_cols = *(const int**)((char*)style + 0xa8);
    int num_players = call_style_num_players(gStyle);

    double time = call_get_cursor_time(gView);
    const char* nbeg = call_notes_begin(gNotes);
    const char* nend = call_notes_end(gNotes);
    int ncount = (int)((nend - nbeg) / 0x28);
    int num_cols = get_style_num_cols(style, nbeg, ncount);

    int allow_footswitch = dlg ? (*(const uint8_t*)((const char*)dlg + 0x218) != 0) : 1;
    int allow_crossover  = dlg ? (*(const uint8_t*)((const char*)dlg + 0x219) != 0) : 1;

    update_coop_solver_if_needed(nbeg, ncount, style, num_players, allow_footswitch, allow_crossover);

    int prevNote[2] = {-1, -1};
    int nextNote[2] = {-1, -1};

    for (int n = 0; n < ncount; ++n) {
        const char* np = nbeg + (size_t)n * 0x28;
        double nt = *(const double*)(np + 0x10);
        if (nt > time) break;
        uint32_t f0 = *(const uint32_t*)(np + 0x20);
        int player = (int)(*(const uint32_t*)(np + 0x24) & 0xffffff);
        if ((f0 & 9) || player != pn) continue;
        int foot = (s_note_foot && n < s_note_foot_cap) ? (int)s_note_foot[n] : 0;
        prevNote[foot] = n;
    }

    for (int n = ncount - 1; n >= 0; --n) {
        const char* np = nbeg + (size_t)n * 0x28;
        double nt = *(const double*)(np + 0x10);
        if (nt <= time) break;
        uint32_t f0 = *(const uint32_t*)(np + 0x20);
        int player = (int)(*(const uint32_t*)(np + 0x24) & 0xffffff);
        if ((f0 & 9) || player != pn) continue;
        int foot = (s_note_foot && n < s_note_foot_cap) ? (int)s_note_foot[n] : 0;
        nextNote[foot] = n;
    }

    int init_c[2];
    get_player_init_feet(style, pn, num_cols, &init_c[0], &init_c[1]);

    int pcol[2], ncol[2];
    int gx[2], gy[2], ex[2], ey[2];
    double curTime[2], holdEnd[2], endTime[2];

    for (int f = 0; f < 2; ++f) {
        if (prevNote[f] >= 0) {
            const char* np = nbeg + (size_t)prevNote[f] * 0x28;
            int col = *(const int*)(np + 0x04);
            if (col < 0 || col >= num_cols) col = init_c[f];
            pcol[f] = col;
            gx[f] = pad_cols[col * 2 + 0];
            gy[f] = pad_cols[col * 2 + 1];
            curTime[f] = *(const double*)(np + 0x10);
            holdEnd[f] = *(const double*)(np + 0x18);
            if (holdEnd[f] < curTime[f]) holdEnd[f] = curTime[f];
        } else {
            pcol[f] = init_c[f];
            gx[f] = pad_cols[init_c[f] * 2 + 0];
            gy[f] = pad_cols[init_c[f] * 2 + 1];
            curTime[f] = -1e9;
            holdEnd[f] = -1e9;
        }

        ncol[f] = pcol[f];
        ex[f] = gx[f];
        ey[f] = gy[f];
        endTime[f] = holdEnd[f];
        if (nextNote[f] >= 0) {
            const char* np = nbeg + (size_t)nextNote[f] * 0x28;
            int col = *(const int*)(np + 0x04);
            if (col < 0 || col >= num_cols) col = pcol[f];
            ncol[f] = col;
            ex[f] = pad_cols[col * 2 + 0];
            ey[f] = pad_cols[col * 2 + 1];
            endTime[f] = *(const double*)(np + 0x10);
        }
    }

    for (int f = 0; f < 2; ++f) {
        int o = 1 - f;
        int p1[2], p2[2];
        uint64_t pk1 = (uint64_t)(uint32_t)gx[f] | ((uint64_t)(uint32_t)gy[f] << 32);
        uint64_t pk2 = (uint64_t)(uint32_t)ex[f] | ((uint64_t)(uint32_t)ey[f] << 32);
        get_draw_pos(dlg, p1, pk1);
        get_draw_pos(dlg, p2, pk2);
        float fx = (float)p1[0], fy = (float)p1[1];
        int handled = 0;

        /* Body-follow: if this foot is free (not holding) and stranded >2 cols from the
         * other foot's active pad, walk it across together with the body instead of splitting. */
        if (time > holdEnd[f] + 1e-6) {
            int ref_col = pcol[o];
            double ref_t = curTime[o];
            if (nextNote[o] >= 0 && (endTime[o] - time) < 0.35 && time > holdEnd[o]) {
                ref_col = ncol[o];
                ref_t = endTime[o];
            } else if (prevNote[o] < 0 && nextNote[o] >= 0) {
                ref_col = ncol[o];
                ref_t = endTime[o];
            }
            int ref_x = pad_cols[ref_col * 2 + 0];
            int gap_prev = (gx[f] > ref_x) ? (gx[f] - ref_x) : (ref_x - gx[f]);

            if (gap_prev > 2) {
                int gap_next = (ex[f] > ref_x) ? (ex[f] - ref_x) : (ref_x - ex[f]);
                if (nextNote[f] >= 0 && gap_next <= 2) {
                    /* Upcoming note for this foot is already on the new pad: walk over with the body */
                    double arrive = (ref_t > holdEnd[f] + 0.15) ? ref_t : (holdEnd[f] + 0.15);
                    if (arrive > endTime[f]) arrive = endTime[f];
                    double startMove = arrive - 0.35;
                    if (startMove < holdEnd[f]) startMove = holdEnd[f];
                    double d = (arrive <= startMove) ? 1.0 : ((time - startMove) / (arrive - startMove));
                    if (d < 0.0) d = 0.0;
                    if (d > 1.0) d = 1.0;
                    float s = (float)(d * d * (3.0 - 2.0 * d));
                    fx += ((float)p2[0] - fx) * s;
                    fy += ((float)p2[1] - fy) * s;
                    handled = 1;
                } else {
                    /* No upcoming note on the new pad yet: walk to a natural companion spot on ref_col's pad */
                    int cc = pick_companion_col(ref_col, f, pad_cols, num_cols);
                    int cx = pad_cols[cc * 2 + 0];
                    int cy = pad_cols[cc * 2 + 1];
                    int pc[2];
                    uint64_t pkc = (uint64_t)(uint32_t)cx | ((uint64_t)(uint32_t)cy << 32);
                    get_draw_pos(dlg, pc, pkc);

                    double arrive = (ref_t > holdEnd[f] + 0.15) ? ref_t : (holdEnd[f] + 0.15);
                    double startMove = arrive - 0.35;
                    if (startMove < holdEnd[f]) startMove = holdEnd[f];
                    double d = (arrive <= startMove) ? 1.0 : ((time - startMove) / (arrive - startMove));
                    if (d < 0.0) d = 0.0;
                    if (d > 1.0) d = 1.0;
                    float s = (float)(d * d * (3.0 - 2.0 * d));
                    fx += ((float)pc[0] - fx) * s;
                    fy += ((float)pc[1] - fy) * s;

                    if (nextNote[f] >= 0 && endTime[f] > arrive) {
                        double startMove2 = endTime[f] - 0.35;
                        if (startMove2 < arrive) startMove2 = arrive;
                        if (time > startMove2) {
                            double d2 = (time - startMove2) / (endTime[f] - startMove2);
                            if (d2 < 0.0) d2 = 0.0;
                            if (d2 > 1.0) d2 = 1.0;
                            float s2 = (float)(d2 * d2 * (3.0 - 2.0 * d2));
                            fx += ((float)p2[0] - fx) * s2;
                            fy += ((float)p2[1] - fy) * s2;
                        }
                    }
                    handled = 1;
                }
            }
        }

        if (!handled && time > holdEnd[f] && endTime[f] > holdEnd[f]) {
            double startMove = endTime[f] - 0.35;
            if (startMove < holdEnd[f]) startMove = holdEnd[f];
            double d = (time - startMove) / (endTime[f] - startMove);
            if (d < 0.0) d = 0.0;
            if (d > 1.0) d = 1.0;
            float s = (float)(d * d * (3.0 - 2.0 * d));
            fx += ((float)p2[0] - fx) * s;
            fy += ((float)p2[1] - fy) * s;
        }

        float scale;
        if (prevNote[f] >= 0 && time >= curTime[f] && time <= holdEnd[f]) {
            scale = 0.84f;
        } else {
            double dt1 = (prevNote[f] >= 0) ? fabs(curTime[f] - time) : 10.0;
            double dt2 = (nextNote[f] >= 0) ? fabs(endTime[f] - time) : 10.0;
            double dt = dt1 < dt2 ? dt1 : dt2;
            scale = (float)(0.80 + dt * 5.0);
            if (scale > 1.0f) scale = 1.0f;
        }

        out[f * 3 + 0] = fx;
        out[f * 3 + 1] = fy;
        out[f * 3 + 2] = scale;
    }
}

static void Hook_DrawFeet(void* dlg, void* batch) {
    void* gStyle = *(void**)(g_base + 0x146daf8);
    void* gNotes = *(void**)(g_base + 0x146daf0);
    void* gView  = *(void**)(g_base + 0x146da48);
    BatchDrawFn draw_spr = (BatchDrawFn)(g_base + 0xe2fd10);

    int numPlayers = call_style_num_players(gStyle);
    if (numPlayers <= 0) return;
    if (numPlayers > 16) numPlayers = 16;

    double time = call_get_cursor_time(gView);
    const char* nbeg = call_notes_begin(gNotes);
    const char* nend = call_notes_end(gNotes);
    int ncount = (int)((nend - nbeg) / 0x28);

    uint8_t hasPlayer[16] = {0};
    double minDist[16];
    for (int i = 0; i < 16; ++i) minDist[i] = 9999.0;

    for (int n = 0; n < ncount; ++n) {
        const char* np = nbeg + (size_t)n * 0x28;
        uint32_t f0 = *(const uint32_t*)(np + 0x20);
        if (f0 & 9) continue; /* skip mine(1) and fake(8) */
        int p = (int)(*(const uint32_t*)(np + 0x24) & 0xffffff);
        if (p < 0 || p >= numPlayers) continue;
        hasPlayer[p] = 1;
        double nt = *(const double*)(np + 0x10);
        double ne = *(const double*)(np + 0x18);
        if (ne < nt) ne = nt;
        double d = 0.0;
        if (time < nt) d = nt - time;
        else if (time > ne) d = time - ne;
        if (d < minDist[p]) minDist[p] = d;
    }

    static const float player_rgb[5][3] = {
        {1.00f, 0.36f, 0.36f}, /* P1 Red */
        {0.32f, 0.66f, 1.00f}, /* P2 Blue */
        {1.00f, 0.83f, 0.25f}, /* P3 Gold/Yellow */
        {0.30f, 0.88f, 0.45f}, /* P4 Green */
        {0.82f, 0.42f, 1.00f}, /* P5 Purple */
    };

    void* sprL = (char*)dlg + 0x1b8;
    void* sprR = (char*)dlg + 0x1e0;

    for (int p = 0; p < numPlayers; ++p) {
        if (!hasPlayer[p] && !(p == 0 && ncount == 0)) continue;
        float alpha = 1.0f;
        if (ncount > 0) {
            if (minDist[p] > 2.5) continue;
            if (minDist[p] > 1.5) alpha = (float)(1.0 - (minDist[p] - 1.5));
        }

        int ci = (p < 5) ? p : (p % 5);
        uint32_t col = pack_rgba(player_rgb[ci][0], player_rgb[ci][1], player_rgb[ci][2], alpha);

        float feet[6];
        Hook_GetFeetPositions(dlg, feet, p);
        float lx = feet[0], ly = feet[1], lscale = feet[2];
        float rx = feet[3], ry = feet[4], rscale = feet[5];

        float rot = 0.0f;
        if (fabsf(lx - rx) + fabsf(ly - ry) > 0.1f) {
            if (rx >= lx) {
                rot = atan2f(ry - ly, rx - lx);
                if (rot > 0.45f) rot = 0.45f;
                if (rot < -0.45f) rot = -0.45f;
            } else {
                rot = atan2f(ly - ry, lx - rx);
                if (rot > 0.55f) rot = 0.55f;
                if (rot < -0.55f) rot = -0.55f;
            }
        }

        draw_spr(sprL, batch, lx, ly, rot, lscale, col);
        draw_spr(sprR, batch, rx, ry, rot, rscale, col);
    }
}

/* =========================================================================
 * Gimmick Preview Alignment Fix (Ctrl+Shift+P)
 * Fixes missing DPI scaling in ViewImpl::shiftReceptorForPreview (0x2fa600)
 * and keeps wide (10-panel Co-op) Preview notefields inside the viewport.
 * ========================================================================= */
typedef void (*PreviewDrawFn)(void* preview);
typedef void (*ShiftReceptorFn)(void* gView, uint8_t isEnabled);

static PreviewDrawFn orig_preview_draw = NULL;

static int call_view_get_preview_offset_px(void* gView) {
    void** vt = *(void***)gView;
    int (*fn)(void*) = (int (*)(void*))vt[0x98 / 8];
    return fn(gView);
}

static void call_view_get_notefield_coords(void* gView, int out_coords[4]) {
    void** vt = *(void***)gView;
    void* (*fn)(void*, int*) = (void* (*)(void*, int*))vt[0xb8 / 8];
    fn(gView, out_coords);
}

static void fit_preview_in_viewport(void* gView, int force_balance) {
    if (!gView) return;
    int rect_x = *(const int*)((const char*)gView + 0x10);
    int rect_w = *(const int*)((const char*)gView + 0x18);
    if (rect_w < 200) return;

    int coords[4] = {0, 0, 0, 0};
    call_view_get_notefield_coords(gView, coords);
    int main_xc = coords[1];
    int span_half = (coords[2] - coords[0]) / 2;
    if (span_half < 0) span_half = -span_half;

    int* p_recX = (int*)((char*)gView + 0x6c);
    int* p_po   = (int*)((char*)gView + 0x70);
    int cur_po  = *p_po;
    int off_px  = call_view_get_preview_offset_px(gView);

    /* ViewImpl::applyZoomScale computes ((int)(scaleLevel * 64.0) * x) >> 8 = x * (scaleLevel / 4.0) */
    double scale_level = *(const double*)((const char*)gView + 0x80);
    double zoom_factor = (scale_level >= 0.2) ? (scale_level / 4.0) : 1.0;

    double k = zoom_factor;
    if (cur_po != 0 && off_px != 0) {
        double est = fabs((double)off_px / (double)cur_po);
        if (est >= 0.1 && est <= 10.0) k = est;
    }
    double dpi = k / zoom_factor;
    if (dpi < 0.75) dpi = 1.0;
    if (dpi > 4.0)  dpi = 4.0;

    /* coords[0]..coords[2] already spans outer edges of all columns; add small visual padding */
    int nf_half_w  = span_half + (int)(8.0 * dpi + 0.5);

    int margin_l   = (int)(16.0 * dpi + 0.5);
    int margin_r   = (int)(56.0 * dpi + 0.5); /* leave room for right minimap */
    int safe_left  = rect_x + margin_l;
    int safe_right = rect_x + rect_w - margin_r;
    int safe_w     = safe_right - safe_left;
    if (safe_w < 200) return;

    int view_mid = rect_x + rect_w / 2;
    int safe_mid = (safe_left + safe_right) / 2;

    if (off_px >= 0) {
        int min_gap     = (int)(36.0 * dpi + 0.5);
        int min_sep_off = 2 * nf_half_w + min_gap;
        int max_fit_off = safe_w - 2 * nf_half_w;

        int preview_right   = main_xc + off_px + nf_half_w;
        int main_left       = main_xc - nf_half_w;
        int is_overlapping  = (off_px < min_sep_off);
        int is_out_right    = (preview_right > safe_right);
        int is_out_left     = (main_left < safe_left);

        if (is_overlapping || is_out_right || is_out_left || force_balance) {
            int new_off_px = off_px;

            if (max_fit_off >= min_sep_off) {
                /* Both notefields comfortably fit side-by-side with zero overlap */
                if (new_off_px < min_sep_off) {
                    /* Separated cleanly in the sweet spot between min_sep_off and max_fit_off */
                    new_off_px = min_sep_off + (max_fit_off - min_sep_off) / 2;
                } else if (new_off_px > max_fit_off) {
                    new_off_px = max_fit_off;
                }
            } else {
                /* Tight window: NEVER overlap Main & Preview; keep minimal non-overlapping gap */
                int tight_sep = 2 * nf_half_w + (int)(16.0 * dpi + 0.5);
                new_off_px = tight_sep;
            }

            if (new_off_px != off_px && k > 0.05) {
                int new_po = (int)((double)new_off_px / k + 0.5);
                if (new_po < 100) new_po = 100;
                *p_po = new_po;
                off_px = call_view_get_preview_offset_px(gView);
            }

            int target_main_xc = safe_mid - off_px / 2;
            /* Always guarantee Preview right edge stays inside safe_right */
            if (target_main_xc + off_px + nf_half_w > safe_right) {
                target_main_xc = safe_right - nf_half_w - off_px;
            }
            if (target_main_xc - nf_half_w < safe_left &&
                safe_left + 2 * nf_half_w + off_px <= safe_right) {
                target_main_xc = safe_left + nf_half_w;
            }
            *p_recX = target_main_xc - view_mid;
        }
    } else {
        int min_gap      = (int)(36.0 * dpi + 0.5);
        int min_sep_off  = 2 * nf_half_w + min_gap;
        int max_fit_off  = safe_w - 2 * nf_half_w;
        int abs_off      = -off_px;
        int preview_left = main_xc + off_px - nf_half_w;
        int main_right   = main_xc + nf_half_w;

        if (abs_off < min_sep_off || preview_left < safe_left || main_right > safe_right || force_balance) {
            int new_abs = abs_off;
            if (max_fit_off >= min_sep_off) {
                if (new_abs < min_sep_off) new_abs = min_sep_off + (max_fit_off - min_sep_off) / 2;
                else if (new_abs > max_fit_off) new_abs = max_fit_off;
            } else {
                new_abs = 2 * nf_half_w + (int)(16.0 * dpi + 0.5);
            }
            if (new_abs != abs_off && k > 0.05) {
                int new_po = -(int)((double)new_abs / k + 0.5);
                if (new_po > -100) new_po = -100;
                *p_po = new_po;
                off_px = call_view_get_preview_offset_px(gView);
            }
            int target_main_xc = safe_mid - off_px / 2;
            if (target_main_xc + off_px - nf_half_w < safe_left) {
                target_main_xc = safe_left + nf_half_w - off_px;
            }
            *p_recX = target_main_xc - view_mid;
        }
    }
}

static void Hook_ShiftReceptorForPreview(void* gView, uint8_t isEnabled) {
    if (!gView) return;
    int off_px = call_view_get_preview_offset_px(gView);
    int* p_recX = (int*)((char*)gView + 0x6c);
    if (isEnabled) {
        *p_recX -= off_px / 2;
        fit_preview_in_viewport(gView, 1);
    } else {
        *p_recX += off_px / 2;
    }
}

/* =========================================================================
 * PumpSanity Live Game Preview Renderer & Effects (integrated in Ctrl+Shift+P)
 * Left side: Editor with raw parameters/tags
 * Right side: Real-time gameplay preview (Vanish/Hidden/Sudden, #ATTACKS,
 *             Receptor Hit Flash/Explosion, Hold Glow, PERFECT & COMBO, HUD)
 * ========================================================================= */
typedef struct {
    uint64_t a, b, c;
} AvBatchTC;

typedef struct {
    void* font;
    int fontSize;
    uint32_t flags;
    uint32_t textColor;
    uint32_t shadowColor;
} AvTextStyle;

typedef void      (*PreviewYConvInitFn)(void* conv, int mode, uint8_t reverse);
typedef int       (*PreviewYConvNoteFn)(void* conv, int row, double time);
typedef int       (*RowToQuantFn)(int row);
typedef void      (*RendererVoidFn)(void);
typedef void      (*RendererIntFn)(int v);
typedef void*     (*TexHandleFn)(void* tex);
typedef void      (*BindTexFn)(void* handle);
typedef AvBatchTC* (*RendererBatchTCFn)(AvBatchTC* out);
typedef void      (*BatchTCFlushFn)(AvBatchTC* batch);
typedef void      (*ScissorPushFn)(const int rect[4]);
typedef void      (*DrawFillFn)(const int rect[4], uint32_t color);
typedef void      (*BatchDrawHoldColorFn)(void* spr, AvBatchTC* batch, int x, int y0, int y1, uint32_t rgba);
typedef void      (*BatchDrawColorFn)(void* spr, AvBatchTC* batch, int x, int y, uint32_t rgba);
typedef void      (*TextStyleFn)(AvTextStyle* ts);
typedef void      (*TextArrangeFn)(int align, const AvTextStyle* ts, const char* str);
typedef void      (*TextDrawFn)(uint64_t packed_xy);

static double call_get_cursor_beat(void* gView) {
    void** vt = *(void***)gView;
    double (*fn)(void*) = (double (*)(void*))vt[0x170 / 8];
    return fn(gView);
}

static uint8_t call_chart_is_closed(void* gChart) {
    void** vt = *(void***)gChart;
    uint8_t (*fn)(void*) = (uint8_t (*)(void*))vt[0x10 / 8];
    return fn(gChart);
}

static void* call_noteskin_get(void* gNoteskin) {
    void** vt = *(void***)gNoteskin;
    void* (*fn)(void*) = (void* (*)(void*))vt[0x38 / 8];
    return fn(gNoteskin);
}

static int get_active_chart_index(void) {
    void* gSimfile = *(void**)(g_base + 0x146db10);
    if (!gSimfile) return 0;
    return *(const int*)((const char*)gSimfile + 0x1c);
}

/* Per-frame shared state between Hook_PreviewDraw and Hook_PreviewDrawNotes */
static ActiveMods g_frame_mods;
static int g_frame_chart_idx = 0;
static uint32_t g_frame_nmod_seen = 0; /* bitmask of NMOD_* visible on screen this frame */
static float g_frame_dpi = 1.0f;

static float clampf_01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

static float compute_note_alpha(float dist_from_rec, float dpi, uint8_t nmod, const ActiveMods* am, double time) {
    float a = 1.0f;

    /* PumpSanity-style Vanish / Hidden fade curve */
    float van_start = 310.0f * dpi;
    float van_end   = 130.0f * dpi;
    float va = clampf_01((dist_from_rec - van_end) / (van_start - van_end));

    /* PumpSanity-style Sudden fade-in curve */
    float sud_far  = 295.0f * dpi;
    float sud_near = 140.0f * dpi;
    float sa = clampf_01((sud_far - dist_from_rec) / (sud_far - sud_near));

    if (nmod == NMOD_HIDDEN) {
        a = 0.0f;
    } else if (nmod == NMOD_VANISH) {
        a *= va;
    } else if (nmod == NMOD_SUDDEN) {
        a *= sa;
    } else if (nmod == NMOD_FLASH) {
        a *= (0.5f + 0.5f * sinf((float)time * 24.0f));
    }

    if (am) {
        float h = clampf_01(am->vals[ATK_HIDDEN]);
        if (h > 0.001f) a *= (1.0f - h) + h * va;

        float s = clampf_01(am->vals[ATK_SUDDEN]);
        if (s > 0.001f) a *= (1.0f - s) + s * sa;

        float st = clampf_01(am->vals[ATK_STEALTH]);
        if (st > 0.001f) a *= (1.0f - st);

        float bl = clampf_01(am->vals[ATK_BLINK]);
        if (bl > 0.001f) {
            float bv = (sinf((float)time * 28.0f) >= 0.0f) ? 1.0f : 0.0f;
            a *= (1.0f - bl) + bl * bv;
        }
    }
    return clampf_01(a);
}

static void apply_attack_xy(int col, int numCols, const int* colX, int recY, uint8_t isRev,
                            float dpi, double time, double beat, const ActiveMods* am,
                            int* io_x, int* io_y) {
    if (!am || !am->has_any) return;

    float x = (float)(*io_x);
    float y = (float)(*io_y);
    float dir = isRev ? -1.0f : 1.0f;
    float dist = (y - (float)recY) * dir;

    if (fabsf(am->vals[ATK_FLIP]) > 0.001f && numCols > 1) {
        int mcol = numCols - 1 - col;
        float mx = (float)colX[mcol];
        x += am->vals[ATK_FLIP] * (mx - x);
    }
    if (fabsf(am->vals[ATK_INVERT]) > 0.001f && numCols > 1) {
        int icol = (col ^ 1);
        if (icol >= numCols) icol = col;
        x += am->vals[ATK_INVERT] * ((float)colX[icol] - x);
    }
    if (fabsf(am->vals[ATK_CROSS]) > 0.001f && numCols >= 4) {
        int ccol = (col == 1) ? 2 : ((col == 2) ? 1 : col);
        if (numCols == 10) {
            int p = col % 5, base = col - p;
            int map5[5] = {0, 3, 2, 1, 4};
            ccol = base + map5[p];
        }
        x += am->vals[ATK_CROSS] * ((float)colX[ccol] - x);
    }
    if (fabsf(am->vals[ATK_BEAT]) > 0.001f) {
        x += am->vals[ATK_BEAT] * 56.0f * dpi * sinf((float)beat * 3.14159265f);
    }
    if (fabsf(am->vals[ATK_DRUNK]) > 0.001f) {
        x += am->vals[ATK_DRUNK] * 34.0f * dpi * sinf((float)time * 2.6f + y * 0.012f + (float)col * 0.55f);
    }

    float y_off = 0.0f;
    if (fabsf(am->vals[ATK_TIPSY]) > 0.001f) {
        y_off += am->vals[ATK_TIPSY] * 24.0f * dpi * cosf((float)time * 2.4f + (float)col * 1.8f);
    }
    if (fabsf(am->vals[ATK_WAVE]) > 0.001f) {
        y_off += am->vals[ATK_WAVE] * 32.0f * dpi * sinf(dist * 0.016f);
    }
    if (fabsf(am->vals[ATK_BOOST]) > 0.001f && dist > 0.0f) {
        float d = dist / (600.0f * dpi);
        if (d > 1.5f) d = 1.5f;
        y_off -= dir * am->vals[ATK_BOOST] * 180.0f * dpi * d * d;
    }
    if (fabsf(am->vals[ATK_BRAKE]) > 0.001f && dist > 0.0f) {
        float d = dist / (600.0f * dpi);
        if (d > 1.5f) d = 1.5f;
        y_off += dir * am->vals[ATK_BRAKE] * 180.0f * dpi * d * d;
    }
    if (fabsf(am->vals[ATK_BOOMERANG]) > 0.001f && dist > 0.0f) {
        y_off += dir * am->vals[ATK_BOOMERANG] * (220.0f * dpi * sinf(dist / (220.0f * dpi)) - dist * 0.30f);
    }

    *io_x = (int)(x + (x >= 0.0f ? 0.5f : -0.5f));
    *io_y = (int)(y + y_off + (y + y_off >= 0.0f ? 0.5f : -0.5f));
}

static void Hook_PreviewDrawNotes(void* preview) {
    if (!preview) return;
    void* gNoteskin = *(void**)(g_base + 0x146db18);
    void* gNotes    = *(void**)(g_base + 0x146daf0);
    void* gView     = *(void**)(g_base + 0x146da48);
    if (!gNoteskin || !gNotes || !gView) return;

    void* noteskin = call_noteskin_get(gNoteskin);
    if (!noteskin) return;

    PreviewYConvInitFn   yconv_init       = (PreviewYConvInitFn)(g_base + 0x2ff790);
    RowToQuantFn         row_to_quant     = (RowToQuantFn)(g_base + 0x2d3d30);
    RendererVoidFn       reset_color      = (RendererVoidFn)(g_base + 0xe2f890);
    RendererIntFn        bind_shader      = (RendererIntFn)(g_base + 0xe2ea70);
    TexHandleFn          tex_handle       = (TexHandleFn)(g_base + 0xe24350);
    BindTexFn            bind_tex         = (BindTexFn)(g_base + 0xe2eab0);
    RendererBatchTCFn    renderer_batchtc = (RendererBatchTCFn)(g_base + 0xe2ea40);
    BatchTCFlushFn       batch_flush      = (BatchTCFlushFn)(g_base + 0xe2f430);
    ScissorPushFn        push_scissor     = (ScissorPushFn)(g_base + 0xe2f6d0);
    RendererVoidFn       pop_scissor      = (RendererVoidFn)(g_base + 0xe2f480);
    RendererIntFn        set_scale        = (RendererIntFn)(g_base + 0xe300f0);
    BatchDrawHoldColorFn draw_hold_col    = (BatchDrawHoldColorFn)(g_base + 0xe2fb90);
    BatchDrawColorFn     draw_spr_col     = (BatchDrawColorFn)(g_base + 0xe2fc40);
    BatchDrawFn          draw_spr_rot     = (BatchDrawFn)(g_base + 0xe2fd10);

    const int* colX       = (const int*)((const char*)preview + 0x60);
    int leftX             = *(const int*)((const char*)preview + 0xe0);
    int recY              = *(const int*)((const char*)preview + 0xe4);
    int fieldW            = *(const int*)((const char*)preview + 0xe8);
    int bottomY           = *(const int*)((const char*)preview + 0xec);
    int noteScale         = *(const int*)((const char*)preview + 0xf0);
    int numCols           = *(const int*)((const char*)preview + 0xf4);
    double speedMult      = *(const double*)((const char*)preview + 0xf8);
    double curRow         = *(const double*)((const char*)preview + 0x100);
    uint8_t useCrop       = *(const uint8_t*)((const char*)preview + 0x10a);
    int cropDist          = *(const int*)((const char*)preview + 0x118);
    uint8_t showFakeNotes = *(const uint8_t*)((const char*)preview + 0x11c);
    uint8_t showFakeRegs  = *(const uint8_t*)((const char*)preview + 0x11d);
    uint8_t isRev         = *(const uint8_t*)((const char*)preview + 0x120);
    int mode              = *(const int*)((const char*)preview + 0x124);

    if (numCols <= 0 || numCols > 32) return;

    int pushed_scissor = 0;
    if (useCrop && cropDist != 0) {
        int srect[4];
        srect[0] = leftX - 32;
        srect[1] = recY + ((cropDist >= 0) ? -32 : cropDist);
        srect[2] = fieldW + 64;
        srect[3] = ((cropDist < 0) ? -cropDist : cropDist) + 32;
        push_scissor(srect);
        pushed_scissor = 1;
    }

    double curTime = call_get_cursor_time(gView);
    double curBeat = call_get_cursor_beat(gView);
    float dpi = g_frame_dpi;
    float dir = isRev ? -1.0f : 1.0f;

    /* Apply Mini/Tiny scale if active */
    int effScale = noteScale;
    if (fabsf(g_frame_mods.vals[ATK_MINI]) > 0.001f) {
        float sc = 1.0f - 0.5f * g_frame_mods.vals[ATK_MINI];
        if (sc < 0.25f) sc = 0.25f;
        if (sc > 2.0f)  sc = 2.0f;
        effScale = (int)((float)noteScale * sc + 0.5f);
        if (effScale < 32) effScale = 32;
        set_scale(effScale);
    }

    uint8_t yconv_buf[64];
    memset(yconv_buf, 0, sizeof(yconv_buf));
    yconv_init(yconv_buf, mode, isRev);
    PreviewYConvNoteFn yconv_note = *(PreviewYConvNoteFn*)(yconv_buf + 0x30);

    const char* nbeg = call_notes_begin(gNotes);
    const char* nend = call_notes_end(gNotes);

    EnterCriticalSection(&g_gimmick_cs);
    const ChartGimmick* cg = (g_frame_chart_idx >= 0 && g_frame_chart_idx < g_num_chart_gimmicks)
                             ? &g_chart_gimmicks[g_frame_chart_idx] : NULL;

    /* Pass 1: Holds, Rolls, Taps, Mines */
    reset_color();
    bind_shader(2);
    bind_tex(tex_handle((char*)noteskin + 0x50));
    AvBatchTC batch;
    renderer_batchtc(&batch);

    const char* notesBase    = *(const char**)((const char*)noteskin + 0x08);
    const char* minesBase    = *(const char**)((const char*)noteskin + 0x10);
    const char* holdBodyBase = *(const char**)((const char*)noteskin + 0x18);
    const char* holdTailBase = *(const char**)((const char*)noteskin + 0x20);
    const int*  holdYArr     = *(const int**)((const char*)noteskin + 0x48);

    float dizzy = g_frame_mods.vals[ATK_DIZZY];
    float rotScale = (float)effScale / 256.0f;

    for (const char* np = nbeg; np < nend; np += 0x28) {
        int row      = *(const int*)(np + 0x00);
        int col      = *(const int*)(np + 0x04);
        int endrow   = *(const int*)(np + 0x08);
        double nt    = *(const double*)(np + 0x10);
        double endt  = *(const double*)(np + 0x18);
        uint32_t f0  = *(const uint32_t*)(np + 0x20);
        uint32_t f1  = *(const uint32_t*)(np + 0x24);

        if (col < 0 || col >= numCols) continue;
        if (!((f0 & 1) || (f0 & 8))) {
            if (curRow > (double)endrow) continue;
        }
        if ((double)row > curRow + 960.0) continue;

        int raw_h = yconv_note(yconv_buf, row, nt);
        int raw_t = (endrow == row) ? raw_h : yconv_note(yconv_buf, endrow, endt);

        int y_head = (int)((double)recY - (double)raw_h * speedMult);
        int y_tail = (endrow == row) ? y_head : (int)((double)recY - (double)raw_t * speedMult);

        int x_head = colX[col];
        int x_tail = x_head;
        apply_attack_xy(col, numCols, colX, recY, isRev, dpi, curTime, curBeat, &g_frame_mods, &x_head, &y_head);
        if (endrow > row) {
            apply_attack_xy(col, numCols, colX, recY, isRev, dpi, curTime, curBeat, &g_frame_mods, &x_tail, &y_tail);
        }

        int ymax = (y_head > y_tail) ? y_head : y_tail;
        int ymin = (y_head < y_tail) ? y_head : y_tail;
        if (ymax < -64 || ymin > bottomY + 64) continue;

        uint8_t ssc_fake = 0;
        uint8_t nmod = gimmick_lookup_note_mod(cg, row, col, &ssc_fake);
        if (nmod != NMOD_NONE) g_frame_nmod_seen |= (1u << nmod);

        int quant = row_to_quant(row);
        int ntype = (int)((f0 >> 5) & 0x0f);
        int player = (int)(f1 & 0xffffff);

        float dist_head = (float)(y_head - recY) * dir;
        float dist_tail = (float)(y_tail - recY) * dir;
        float alpha_head = compute_note_alpha(dist_head, dpi, nmod, &g_frame_mods, curTime);
        float alpha_tail = (endrow > row) ? compute_note_alpha(dist_tail, dpi, nmod, &g_frame_mods, curTime) : alpha_head;

        float fake_mul = 1.0f;
        if ((ntype == 4 && showFakeNotes) || ((f0 & 8) && showFakeRegs) || (ssc_fake && showFakeNotes)) {
            fake_mul = 0.55f;
        }
        alpha_head *= fake_mul;
        alpha_tail *= fake_mul;

        /* Draw Hold / Roll body and tail */
        if (endrow > row && holdBodyBase && holdTailBase && holdYArr) {
            int isRoll = (int)((f0 >> 1) & 1);
            int hidx = isRoll * numCols + col;
            const char* bodySpr = holdBodyBase + (size_t)hidx * 40;
            const char* tailSpr = holdTailBase + (size_t)hidx * 40;
            int tailH = *(const int*)(tailSpr + 0x24);

            int dscale = (y_tail >= y_head) ? effScale : -effScale;
            int yoff = (dscale * holdYArr[hidx]) >> 8;
            int half_tail = (dscale * tailH) >> 9;

            float alpha_body = (alpha_head > alpha_tail) ? alpha_head : alpha_tail;
            uint8_t ab = (uint8_t)(alpha_body * 255.0f + 0.5f);
            uint8_t at = (uint8_t)(alpha_tail * 255.0f + 0.5f);
            uint32_t col_body = ((uint32_t)ab << 24) | 0x00ffffffu;
            uint32_t col_tail = ((uint32_t)at << 24) | 0x00ffffffu;

            int is_active_hold = (curRow > (double)row && curRow <= (double)endrow);
            int body_start_y = is_active_hold ? (recY + yoff) : (y_head + yoff);
            if (ab > 2) {
                draw_hold_col((void*)bodySpr, &batch, x_head, body_start_y, y_tail + yoff, col_body);
            }
            if (at > 2) {
                draw_hold_col((void*)tailSpr, &batch, x_head, y_tail - half_tail, y_tail + half_tail, col_tail);
            }
            if (is_active_hold) continue; /* head is held at receptor */
        }

        uint8_t ah = (uint8_t)(alpha_head * 255.0f + 0.5f);
        if (ah <= 2) continue;
        uint32_t col_head = ((uint32_t)ah << 24) | 0x00ffffffu;

        if (ntype == 1) {
            /* Mine */
            if (minesBase) {
                size_t midx = (size_t)(player * numCols + col);
                const char* mSpr = minesBase + midx * 40;
                draw_spr_col((void*)mSpr, &batch, x_head, y_head, col_head);
            }
        } else if (ntype == 0 || ntype == 2 || ntype == 3 || ntype == 4) {
            /* Tap / Hold head / Lift base / Fake */
            if (notesBase) {
                size_t nidx = (size_t)((player * numCols + col) * 9 + quant);
                const char* nSpr = notesBase + nidx * 40;
                if (fabsf(dizzy) > 0.001f) {
                    float rot = (float)(curTime * 4.5 + (double)dist_head * 0.012) * dizzy;
                    draw_spr_rot((void*)nSpr, &batch, (float)x_head, (float)y_head, rot, rotScale, col_head);
                } else {
                    draw_spr_col((void*)nSpr, &batch, x_head, y_head, col_head);
                }
            }
        }
    }
    batch_flush(&batch);

    /* Pass 2: Lift overlays (matching original 0x300889..0x300984) */
    bind_tex(tex_handle((char*)preview + 0x08));
    renderer_batchtc(&batch);
    void* liftSpr = (char*)preview + 0x10;
    for (const char* np = nbeg; np < nend; np += 0x28) {
        uint32_t f0 = *(const uint32_t*)(np + 0x20);
        if ((f0 & 0x1e0u) != 0x60u) continue;
        int row = *(const int*)(np + 0x00);
        int col = *(const int*)(np + 0x04);
        double nt = *(const double*)(np + 0x10);
        if (col < 0 || col >= numCols) continue;
        if ((double)row > curRow + 960.0) continue;

        int raw_h = yconv_note(yconv_buf, row, nt);
        int y_head = (int)((double)recY - (double)raw_h * speedMult);
        int x_head = colX[col];
        apply_attack_xy(col, numCols, colX, recY, isRev, dpi, curTime, curBeat, &g_frame_mods, &x_head, &y_head);
        if (y_head < -32 || y_head > bottomY) continue;

        uint8_t ssc_fake = 0;
        uint8_t nmod = gimmick_lookup_note_mod(cg, row, col, &ssc_fake);
        float alpha = compute_note_alpha((float)(y_head - recY) * dir, dpi, nmod, &g_frame_mods, curTime);
        uint8_t ah = (uint8_t)(alpha * 255.0f + 0.5f);
        if (ah <= 2) continue;
        draw_spr_col(liftSpr, &batch, x_head, y_head, ((uint32_t)ah << 24) | 0x00ffffffu);
    }
    batch_flush(&batch);

    LeaveCriticalSection(&g_gimmick_cs);

    if (effScale != noteScale) {
        set_scale(noteScale);
    }
    if (pushed_scissor) {
        pop_scissor();
    }
}

static void draw_centered_text(int x, int y, int fontSize, uint32_t color, uint32_t shadow, const char* str) {
    TextStyleFn   ts_ctor    = (TextStyleFn)(g_base + 0xe2a270);
    TextArrangeFn tx_arrange = (TextArrangeFn)(g_base + 0xe2bf20);
    TextDrawFn    tx_draw    = (TextDrawFn)(g_base + 0xe2e3d0);
    TextStyleFn   ts_dtor    = (TextStyleFn)(g_base + 0xe28410);

    AvTextStyle ts;
    memset(&ts, 0, sizeof(ts));
    ts_ctor(&ts);
    ts.fontSize = fontSize;
    ts.textColor = color;
    ts.shadowColor = shadow;
    tx_arrange(4 /* Text::MC */, &ts, str);
    uint64_t packed = (uint64_t)(uint32_t)x | ((uint64_t)(uint32_t)y << 32);
    tx_draw(packed);
    ts_dtor(&ts);
}

static void draw_preview_game_overlay(void* preview) {
    void* gNoteskin = *(void**)(g_base + 0x146db18);
    void* gNotes    = *(void**)(g_base + 0x146daf0);
    void* gView     = *(void**)(g_base + 0x146da48);
    if (!gNoteskin || !gNotes || !gView) return;

    void* noteskin = call_noteskin_get(gNoteskin);
    if (!noteskin) return;

    const int* colX   = (const int*)((const char*)preview + 0x60);
    int leftX         = *(const int*)((const char*)preview + 0xe0);
    int recY          = *(const int*)((const char*)preview + 0xe4);
    int fieldW        = *(const int*)((const char*)preview + 0xe8);
    int noteScale     = *(const int*)((const char*)preview + 0xf0);
    int numCols       = *(const int*)((const char*)preview + 0xf4);
    double speedMult  = *(const double*)((const char*)preview + 0xf8);
    uint8_t isRev     = *(const uint8_t*)((const char*)preview + 0x120);
    if (numCols <= 0 || numCols > 32) return;

    double curTime = call_get_cursor_time(gView);
    const char* nbeg = call_notes_begin(gNotes);
    const char* nend = call_notes_end(gNotes);

    double hitAge[32];
    int    hitPlayer[32];
    uint8_t holdActive[32];
    int    holdPlayer[32];
    for (int c = 0; c < 32; ++c) {
        hitAge[c] = 99.0;
        hitPlayer[c] = 0;
        holdActive[c] = 0;
        holdPlayer[c] = 0;
    }

    int combo = 0;
    double lastHitAge = 99.0;
    int anyHold = 0;

    EnterCriticalSection(&g_gimmick_cs);
    const ChartGimmick* cg = (g_frame_chart_idx >= 0 && g_frame_chart_idx < g_num_chart_gimmicks)
                             ? &g_chart_gimmicks[g_frame_chart_idx] : NULL;

    for (const char* np = nbeg; np < nend; np += 0x28) {
        double nt = *(const double*)(np + 0x10);
        if (nt > curTime + 0.001) break;
        uint32_t f0 = *(const uint32_t*)(np + 0x20);
        if (f0 & 9) continue; /* skip mine & fake region */
        int ntype = (int)((f0 >> 5) & 0x0f);
        if (ntype == 1 || ntype == 4) continue; /* skip mine & fake note */

        int row = *(const int*)(np + 0x00);
        int col = *(const int*)(np + 0x04);
        if (col < 0 || col >= numCols) continue;

        uint8_t ssc_fake = 0;
        gimmick_lookup_note_mod(cg, row, col, &ssc_fake);
        if (ssc_fake) continue;

        double endt = *(const double*)(np + 0x18);
        if (endt < nt) endt = nt;
        int player = (int)(*(const uint32_t*)(np + 0x24) & 0xffffff);

        ++combo;
        double age = curTime - nt;
        if (age >= 0.0 && age < hitAge[col]) {
            hitAge[col] = age;
            hitPlayer[col] = player;
        }
        if (age >= 0.0 && age < lastHitAge) {
            lastHitAge = age;
        }

        if (endt > nt + 0.005) {
            double held_dur = ((curTime < endt) ? curTime : endt) - nt;
            if (held_dur > 0.0) {
                combo += (int)(held_dur * 5.0); /* PIU-style hold ticks */
            }
            if (curTime >= nt && curTime <= endt) {
                holdActive[col] = 1;
                holdPlayer[col] = player;
                anyHold = 1;
                lastHitAge = 0.0;
            }
        }
    }
    LeaveCriticalSection(&g_gimmick_cs);

    static const float p_rgb[5][3] = {
        {1.00f, 0.35f, 0.35f},
        {0.30f, 0.72f, 1.00f},
        {1.00f, 0.86f, 0.25f},
        {0.30f, 0.94f, 0.48f},
        {0.85f, 0.45f, 1.00f},
    };

    RendererVoidFn   reset_color      = (RendererVoidFn)(g_base + 0xe2f890);
    RendererIntFn    bind_shader      = (RendererIntFn)(g_base + 0xe2ea70);
    TexHandleFn      tex_handle       = (TexHandleFn)(g_base + 0xe24350);
    BindTexFn        bind_tex         = (BindTexFn)(g_base + 0xe2eab0);
    RendererBatchTCFn renderer_batchtc = (RendererBatchTCFn)(g_base + 0xe2ea40);
    BatchTCFlushFn   batch_flush      = (BatchTCFlushFn)(g_base + 0xe2f430);
    RendererIntFn    set_scale        = (RendererIntFn)(g_base + 0xe300f0);
    BatchDrawColorFn draw_spr_col     = (BatchDrawColorFn)(g_base + 0xe2fc40);
    DrawFillFn       draw_fill        = (DrawFillFn)(g_base + 0xe260b0);

    const char* recOnBase   = *(const char**)((const char*)noteskin + 0x28);
    const char* recGlowBase = *(const char**)((const char*)noteskin + 0x38);

    /* 1. Receptor Hit Flash (Receptor-on pop) */
    if (recOnBase) {
        reset_color();
        bind_shader(2);
        bind_tex(tex_handle((char*)noteskin + 0x58));
        AvBatchTC batch;
        renderer_batchtc(&batch);

        for (int c = 0; c < numCols; ++c) {
            float flash = 0.0f;
            if (holdActive[c]) {
                flash = 0.90f;
            } else if (hitAge[c] < 0.14) {
                flash = (float)(1.0 - hitAge[c] / 0.14);
            }
            if (flash > 0.01f) {
                uint32_t rgba = pack_rgba(1.0f, 1.0f, 1.0f, flash);
                draw_spr_col((void*)(recOnBase + (size_t)c * 40), &batch, colX[c], recY, rgba);
            }
        }
        batch_flush(&batch);
    }

    /* 2. Expanding Hit Explosion + Pulsing Hold Glow */
    if (recGlowBase) {
        reset_color();
        bind_shader(2);
        bind_tex(tex_handle((char*)noteskin + 0x60));
        for (int c = 0; c < numCols; ++c) {
            if (holdActive[c]) {
                int ci = (holdPlayer[c] >= 0 && holdPlayer[c] < 5) ? holdPlayer[c] : 0;
                float pulse = 1.05f + 0.12f * sinf((float)curTime * 30.0f);
                set_scale((int)((float)noteScale * pulse));
                AvBatchTC batch;
                renderer_batchtc(&batch);
                uint32_t col_p = pack_rgba(p_rgb[ci][0], p_rgb[ci][1], p_rgb[ci][2], 0.85f);
                draw_spr_col((void*)(recGlowBase + (size_t)c * 40), &batch, colX[c], recY, col_p);
                uint32_t col_w = pack_rgba(1.0f, 1.0f, 1.0f, 0.55f);
                draw_spr_col((void*)(recGlowBase + (size_t)c * 40), &batch, colX[c], recY, col_w);
                batch_flush(&batch);
            } else if (hitAge[c] < 0.24) {
                float u = (float)(hitAge[c] / 0.24); /* 0 -> 1 */
                float fade = (1.0f - u) * (1.0f - u);
                float burstScale = 1.0f + 0.45f * u;
                int ci = (hitPlayer[c] >= 0 && hitPlayer[c] < 5) ? hitPlayer[c] : 0;

                set_scale((int)((float)noteScale * burstScale));
                AvBatchTC batch;
                renderer_batchtc(&batch);
                uint32_t col_p = pack_rgba(p_rgb[ci][0], p_rgb[ci][1], p_rgb[ci][2], fade * 0.95f);
                draw_spr_col((void*)(recGlowBase + (size_t)c * 40), &batch, colX[c], recY, col_p);
                batch_flush(&batch);

                if (hitAge[c] < 0.10) {
                    float core = (float)(1.0 - hitAge[c] / 0.10);
                    set_scale((int)((float)noteScale * (1.0f + 0.18f * (1.0f - core))));
                    renderer_batchtc(&batch);
                    uint32_t col_w = pack_rgba(1.0f, 1.0f, 1.0f, core * 0.92f);
                    draw_spr_col((void*)(recGlowBase + (size_t)c * 40), &batch, colX[c], recY, col_w);
                    batch_flush(&batch);
                }
            }
        }
        set_scale(noteScale);
    }

    /* 3. Live PERFECT Judgment & COMBO Counter (PumpSanity-style center display) */
    float dpi = g_frame_dpi;
    int cx = leftX + fieldW / 2;
    if (combo > 0 && (lastHitAge < 0.55 || anyHold)) {
        float alpha = 1.0f;
        if (!anyHold && lastHitAge > 0.35) {
            alpha = (float)(1.0 - (lastHitAge - 0.35) / 0.20);
            if (alpha < 0.0f) alpha = 0.0f;
        }
        float pop = (lastHitAge < 0.08) ? (1.0f + 0.22f * (float)(1.0 - lastHitAge / 0.08)) : 1.0f;

        int jy = recY + (isRev ? -(int)(165.0f * dpi) : (int)(165.0f * dpi));
        int sz_perf = (int)(22.0f * dpi * pop + 0.5f);
        uint32_t c_perf   = pack_rgba(0.35f, 0.95f, 1.00f, alpha);
        uint32_t c_shadow = pack_rgba(0.0f, 0.0f, 0.0f, alpha * 0.90f);
        draw_centered_text(cx, jy, sz_perf, c_perf, c_shadow, "PERFECT");

        if (combo >= 2) {
            char cbuf[32];
            snprintf(cbuf, sizeof(cbuf), "%d", combo);
            int sz_num = (int)(30.0f * dpi * pop + 0.5f);
            int sz_lbl = (int)(11.0f * dpi + 0.5f);
            uint32_t c_combo = pack_rgba(1.00f, 0.90f, 0.28f, alpha);
            uint32_t c_clbl  = pack_rgba(1.00f, 1.00f, 1.00f, alpha * 0.90f);
            draw_centered_text(cx, jy + (int)(28.0f * dpi), sz_num, c_combo, c_shadow, cbuf);
            draw_centered_text(cx, jy + (int)(48.0f * dpi), sz_lbl, c_clbl,  c_shadow, "COMBO");
        }
    }

    /* 4. Top Gimmick HUD Strip inside Right Preview */
    char hud[256];
    int hp = 0;
    hp += snprintf(hud + hp, sizeof(hud) - hp, "GAME PREVIEW");
    if (fabs(speedMult - 1.0) > 0.01) {
        hp += snprintf(hud + hp, sizeof(hud) - hp, "  |  SPD %.2fx", speedMult);
    }
    if (g_frame_nmod_seen & (1u << NMOD_VANISH)) hp += snprintf(hud + hp, sizeof(hud) - hp, "  |  VANISH");
    if (g_frame_nmod_seen & (1u << NMOD_HIDDEN)) hp += snprintf(hud + hp, sizeof(hud) - hp, "  |  HIDDEN");
    if (g_frame_nmod_seen & (1u << NMOD_SUDDEN)) hp += snprintf(hud + hp, sizeof(hud) - hp, "  |  SUDDEN");
    if (g_frame_nmod_seen & (1u << NMOD_FLASH))  hp += snprintf(hud + hp, sizeof(hud) - hp, "  |  FLASH");

    static const char* atk_names[ATK_COUNT] = {
        "REVERSE", "HIDDEN", "SUDDEN", "STEALTH", "BLINK",
        "BEAT", "DRUNK", "TIPSY", "WAVE", "BOOST",
        "BRAKE", "BOOMERANG", "FLIP", "INVERT", "CROSS",
        "MINI", "DIZZY"
    };
    for (int k = 0; k < ATK_COUNT; ++k) {
        if (fabsf(g_frame_mods.vals[k]) > 0.01f && hp < (int)sizeof(hud) - 16) {
            hp += snprintf(hud + hp, sizeof(hud) - hp, "  |  %s", atk_names[k]);
        }
    }

    int hud_h = (int)(22.0f * dpi + 0.5f);
    int hud_rect[4] = { leftX, (int)(24.0f * dpi), fieldW, hud_h };
    draw_fill(hud_rect, pack_rgba(0.05f, 0.07f, 0.12f, 0.78f));
    int has_gimmick = (fabs(speedMult - 1.0) > 0.01 || g_frame_nmod_seen != 0 || g_frame_mods.has_any);
    uint32_t hud_col = has_gimmick ? pack_rgba(1.00f, 0.85f, 0.30f, 0.98f)
                                   : pack_rgba(0.65f, 0.90f, 1.00f, 0.90f);
    draw_centered_text(cx, hud_rect[1] + hud_h / 2, (int)(11.0f * dpi + 0.5f),
                       hud_col, pack_rgba(0.0f, 0.0f, 0.0f, 0.9f), hud);
}

static void Hook_PreviewDraw(void* preview) {
    void* gView  = *(void**)(g_base + 0x146da48);
    void* gChart = *(void**)(g_base + 0x146dae8);

    uint8_t enabled = preview ? *(const uint8_t*)((const char*)preview + 0x11e) : 0;
    int chart_open  = gChart ? (!call_chart_is_closed(gChart)) : 0;

    if (gView && enabled && chart_open) {
        uint8_t drag_main    = *(const uint8_t*)((const char*)gView + 0x88);
        uint8_t drag_preview = *(const uint8_t*)((const char*)gView + 0x89);
        if (!drag_main && !drag_preview) {
            fit_preview_in_viewport(gView, 0);
        }

        double scale_level = *(const double*)((const char*)gView + 0x80);
        double zoom_factor = (scale_level >= 0.2) ? (scale_level / 4.0) : 1.0;
        int po = *(const int*)((const char*)gView + 0x70);
        int off_px = call_view_get_preview_offset_px(gView);
        float dpi = 1.0f;
        if (po != 0 && off_px != 0) {
            double k = fabs((double)off_px / (double)po);
            double d = k / zoom_factor;
            if (d >= 0.75 && d <= 4.0) dpi = (float)d;
        }
        g_frame_dpi = dpi;
        g_frame_chart_idx = get_active_chart_index();
        g_frame_nmod_seen = 0;

        double curTime = call_get_cursor_time(gView);
        EnterCriticalSection(&g_gimmick_cs);
        gimmick_eval_active_mods(g_frame_chart_idx, curTime, &g_frame_mods);
        LeaveCriticalSection(&g_gimmick_cs);

        /* Temporarily apply #ATTACKS: Reverse without mutating saved user setting */
        uint8_t* p_rev = (uint8_t*)((char*)preview + 0x120);
        uint8_t saved_rev = *p_rev;
        if (g_frame_mods.vals[ATK_REVERSE] >= 0.5f) {
            *p_rev = saved_rev ? 0 : 1;
        }

        if (orig_preview_draw) {
            orig_preview_draw(preview);
        }

        draw_preview_game_overlay(preview);
        *p_rev = saved_rev;
        return;
    }

    if (orig_preview_draw) {
        orig_preview_draw(preview);
    }
}

static void patch_vtable_slot(uintptr_t slot_addr, uintptr_t expected_fn, void* hook_fn, void** save_orig) {
    uintptr_t cur_fn = *(uintptr_t*)slot_addr;
    if (cur_fn != expected_fn) return;
    if (save_orig) *save_orig = (void*)cur_fn;
    DWORD old;
    VirtualProtect((void*)slot_addr, sizeof(uintptr_t), PAGE_READWRITE, &old);
    *(uintptr_t*)slot_addr = (uintptr_t)hook_fn;
    VirtualProtect((void*)slot_addr, sizeof(uintptr_t), old, &old);
}

static void write_jmp64(uintptr_t addr, void* target);

static void patch_preview_alignment(void) {
    /* ViewImpl::vt[+0x90] (shiftReceptorForPreview @ 0x2fa600) */
    patch_vtable_slot(g_base + 0xf47f48 + 0x90, g_base + 0x2fa600,
                      (void*)&Hook_ShiftReceptorForPreview, NULL);
    /* NotefieldPreviewImpl::vt[+0x08] (draw @ 0x2ffbd0) */
    patch_vtable_slot(g_base + 0xf48588 + 0x08, g_base + 0x2ffbd0,
                      (void*)&Hook_PreviewDraw, (void**)&orig_preview_draw);
    /* NotefieldPreviewImpl::drawNotes (@ 0x300430) -> PumpSanity Game Preview renderer */
    write_jmp64(g_base + 0x300430, (void*)&Hook_PreviewDrawNotes);
}

/* =========================================================================
 * x64 Patching + IAT Hooks
 * ========================================================================= */
static void write_jmp64(uintptr_t addr, void* target) {
    DWORD old;
    VirtualProtect((void*)addr, 16, PAGE_EXECUTE_READWRITE, &old);
    uint8_t* p = (uint8_t*)addr;
    p[0] = 0x48; p[1] = 0xB8; /* mov rax, imm64 */
    *(uint64_t*)(p + 2) = (uint64_t)(uintptr_t)target;
    p[10] = 0xFF; p[11] = 0xE0; /* jmp rax */
    VirtualProtect((void*)addr, 16, old, &old);
}

static void patch_dancing_bot_draw(void) {
    uintptr_t patch_at = g_base + 0x32ac8a;
    uintptr_t resume_at = g_base + 0x32ade6;
    DWORD old;
    VirtualProtect((void*)patch_at, 32, PAGE_EXECUTE_READWRITE, &old);
    uint8_t* p = (uint8_t*)patch_at;
    /* mov rcx, r13           (4C 89 E9)
     * lea rdx, [rsp + 0x48]  (48 8D 54 24 48)
     * mov rax, Hook_DrawFeet (48 B8 <8B>)
     * call rax               (FF D0)
     * jmp resume_at          (E9 <4B>)
     */
    p[0] = 0x4C; p[1] = 0x89; p[2] = 0xE9;
    p[3] = 0x48; p[4] = 0x8D; p[5] = 0x54; p[6] = 0x24; p[7] = 0x48;
    p[8] = 0x48; p[9] = 0xB8;
    *(uint64_t*)(p + 10) = (uint64_t)(uintptr_t)&Hook_DrawFeet;
    p[18] = 0xFF; p[19] = 0xD0;
    p[20] = 0xE9;
    *(int32_t*)(p + 21) = (int32_t)((intptr_t)resume_at - (intptr_t)(patch_at + 25));
    VirtualProtect((void*)patch_at, 32, old, &old);
}

static void hook_iat_v110(void) {
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)g_base;
    IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(g_base + dos->e_lfanew);
    DWORD imp_rva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!imp_rva) return;

    IMAGE_IMPORT_DESCRIPTOR* desc = (IMAGE_IMPORT_DESCRIPTOR*)(g_base + imp_rva);
    for (; desc->Name; ++desc) {
        const char* dll = (const char*)(g_base + desc->Name);
        int is_msvcp = (_stricmp(dll, "MSVCP140.dll") == 0);
        int is_stdio = (_stricmp(dll, "api-ms-win-crt-stdio-l1-1-0.dll") == 0);
        if (!is_msvcp && !is_stdio) continue;

        IMAGE_THUNK_DATA64* oft = (IMAGE_THUNK_DATA64*)(g_base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk));
        IMAGE_THUNK_DATA64* ft  = (IMAGE_THUNK_DATA64*)(g_base + desc->FirstThunk);

        for (; oft->u1.AddressOfData; ++oft, ++ft) {
            if (oft->u1.Ordinal & IMAGE_ORDINAL_FLAG64) continue;
            IMAGE_IMPORT_BY_NAME* ibn = (IMAGE_IMPORT_BY_NAME*)(g_base + oft->u1.AddressOfData);
            const char* name = (const char*)ibn->Name;
            void* replacement = NULL;
            void** save_orig = NULL;

            if (is_msvcp) {
                if (strcmp(name, "?_Fiopen@std@@YAPEAU_iobuf@@PEB_WHH@Z") == 0) {
                    save_orig = (void**)&orig_fiopen_w;
                    replacement = (void*)&hook_fiopen_w;
                } else if (strcmp(name, "?_Fiopen@std@@YAPEAU_iobuf@@PEBDHH@Z") == 0) {
                    save_orig = (void**)&orig_fiopen_a;
                    replacement = (void*)&hook_fiopen_a;
                }
            } else if (is_stdio) {
                if (strcmp(name, "fopen") == 0) {
                    save_orig = (void**)&orig_fopen;
                    replacement = (void*)&hook_fopen;
                } else if (strcmp(name, "fopen_s") == 0) {
                    save_orig = (void**)&orig_fopen_s;
                    replacement = (void*)&hook_fopen_s;
                } else if (strcmp(name, "fclose") == 0) {
                    save_orig = (void**)&orig_fclose;
                    replacement = (void*)&hook_fclose;
                }
            }

            if (replacement && save_orig) {
                DWORD old;
                VirtualProtect(&ft->u1.Function, sizeof(uint64_t), PAGE_READWRITE, &old);
                *save_orig = (void*)(uintptr_t)ft->u1.Function;
                ft->u1.Function = (uint64_t)(uintptr_t)replacement;
                VirtualProtect(&ft->u1.Function, sizeof(uint64_t), old, &old);
            }
        }
    }
}

__declspec(dllexport) void AvCoopInit(void) {
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
        InitializeCriticalSection(&g_temp_cs);
        InitializeCriticalSection(&g_gimmick_cs);
        memset(g_temps, 0, sizeof(g_temps));
        memset(g_chart_gimmicks, 0, sizeof(g_chart_gimmicks));
        g_base = (uintptr_t)GetModuleHandleA(NULL);
        hook_iat_v110();
        write_jmp64(g_base + 0x32a0f0, (void*)&Hook_GetFeetPositions);
        patch_dancing_bot_draw();
        patch_preview_alignment();
    } else if (reason == DLL_PROCESS_DETACH) {
        for (int i = 0; i < 64; ++i) {
            if (g_temps[i].path[0]) DeleteFileW(g_temps[i].path);
        }
        free(s_note_foot);
        s_note_foot = NULL;
        s_note_foot_cap = 0;
        gimmick_clear_all_unlocked();
        DeleteCriticalSection(&g_gimmick_cs);
        DeleteCriticalSection(&g_temp_cs);
    }
    return TRUE;
}
