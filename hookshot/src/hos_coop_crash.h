/* SPDX-License-Identifier: GPL-3.0-or-later
   (oot-remake-multiplayer's patch 0027) A co-op build and Longshot's crash reports and statistics (rc.6's #983).

   A co-op build is not Longshot's to support, so it sends nothing to Longshot's services and never says it is a Longshot
   release (owner's decision, 2026-11-17: crashes go through co-op's own /bugreport and collect-logs):
   - host/hos_crash_dialog.c: no address is ever read (find_addresses), so neither Report automatically nor the silent send
     of longshot_crash.ini is offered; the report's release flag is always 0 ("No (a local or modified build)");
   - Report manually still saves and copies the report, and opens HOS_COOP_CRASH_REPORT_PAGE below, not Longshot's issue
     form (host/hos_crash_dialog.h's words say so);
   - gpu/vk/perf_report.cpp: perf_report_init never starts, so no performance summary is measured or written;
   - nx2/addresses.ini: every address empty, so the build's stamp has no crash_reports= and the sender has nowhere to send.

   The report co-op's players save and send to us still leaves co-op's own log lines out: the module logs through hos_log
   (patch 0001's bridge_log), so the run's log holds the server's address and the players' nicknames. Both readers of the
   log (crash_lines and read_log) ask hos_coop_crash_private first and skip such a line.

   A line as hos_log writes it: "[hos <thread>] [<level>] <text>" (the level tag only when not info); a held line
   (patch 0084) "[hos <thread>] [held] <text>", and Longshot 4's crash writer puts "[longshot pre-crash] " before a
   line. The module's own level word ("debug: ", "warning: ", "error: ", "critical: ", hookshot/compat/common/logging.h)
   may lead the text. (fix-crash-privacy-filter) One rule, the same in patch-v4 0025's coop.rs: every leading "[...]"
   tag skipped (any number), then every level word, then the text's family (the words before its first ':', within
   HOS_COOP_CRASH_FAMILY_MAX characters) is co-op's when it holds the word "coop" (any case, a whole word): "coop:",
   "coop voice:" (patch 0009), "fairy coop:", "coop camera:" (patch 0043) and any new co-op family alike; a family of
   unknown words with "coop" in them is co-op's, which is the safe side. The module (lichii/hook/coop_log_quiet.h
   CoopFamily) also starts every line it writes with "coop: ". Plain C. */
#ifndef HOS_COOP_CRASH_H
#define HOS_COOP_CRASH_H
#include <string.h>

#define HOS_COOP_CRASH_REPORT_PAGE "https://github.com/daurosk/oot-remake-multiplayer/blob/main/docs/setup.md#reporting-a-problem"

#define HOS_COOP_CRASH_FAMILY_MAX 32   /* (Longshot's "thread %-24s lr ..." stack lines are never a family) */

static inline const char *hos_coop_crash_skip_tag(const char *p) {   /* (one "[...] " at p, when there is one) */
    if (*p != '[') return p;
    const char *end = strchr(p, ']');
    if (!end) return p;
    for (p = end + 1; *p == ' '; p++) {}
    return p;
}

static inline int hos_coop_crash_word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static inline int hos_coop_crash_private(const char *line) {
    const char *p = line, *q;
    while ((q = hos_coop_crash_skip_tag(p)) != p) p = q;   /* (every tag, the pre-crash mark too) */
    static const char *const levels[] = {"debug: ", "warning: ", "error: ", "critical: "};
    for (int more = 1; more;) {
        more = 0;
        for (size_t i = 0; i < sizeof levels / sizeof *levels; i++)
            if (!strncmp(p, levels[i], strlen(levels[i]))) {
                p += strlen(levels[i]);
                more = 1;
                break;
            }
    }
    size_t n = 0;   /* (the family: the text before its first ':') */
    while (n < HOS_COOP_CRASH_FAMILY_MAX && p[n] && p[n] != ':' && p[n] != '\n') n++;
    if (p[n] != ':') return 0;
    for (size_t i = 0; i + 4 <= n; i++)
        if ((p[i] | 0x20) == 'c' && (p[i + 1] | 0x20) == 'o' && (p[i + 2] | 0x20) == 'o' && (p[i + 3] | 0x20) == 'p' &&
            (i == 0 || !hos_coop_crash_word_char(p[i - 1])) && (i + 4 == n || !hos_coop_crash_word_char(p[i + 4])))
            return 1;
    return 0;
}
#endif
