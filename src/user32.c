/*
 * user32.dll - just enough UI for console-era programs: MessageBox is drawn
 * in the terminal. Real windowing (Wayland/X11 backend) is on the roadmap.
 *
 * SPDX-License-Identifier: MIT
 */
#include "ntbridge.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MB_TYPEMASK 0xF
#define IDOK  1
#define IDYES 6

static size_t display_width(const char *s)
{
    size_t w = 0;
    for (; *s; s++) if (((unsigned char)*s & 0xC0) != 0x80) w++;   /* count code points */
    return w;
}

static void hline(const char *l, const char *m, const char *r, size_t w)
{
    fputs(l, stderr);
    for (size_t i = 0; i < w + 2; i++) fputs(m, stderr);
    fputs(r, stderr);
    fputc('\n', stderr);
}

static WINAPI int u32_MessageBoxA(void *hwnd, const char *text, const char *caption, DWORD type)
{
    if (!caption) caption = "Error";
    if (!text) text = "";
    fflush(stdout);

    size_t w = display_width(caption);
    char *copy = strdup(text);
    for (char *line = strtok(copy, "\r\n"); line; line = strtok(NULL, "\r\n"))
        if (display_width(line) > w) w = display_width(line);
    free(copy);

    const char *buttons = (type & MB_TYPEMASK) == 4 ? "[ Yes ]  [ No ]"
                        : (type & MB_TYPEMASK) == 1 ? "[ OK ]  [ Cancel ]" : "[ OK ]";
    if (display_width(buttons) > w) w = display_width(buttons);

    int tty = isatty(STDERR_FILENO);
    hline("\u250c", "\u2500", "\u2510", w);
    fprintf(stderr, "\u2502 %s%s%s%*s \u2502\n",
            tty ? "\033[1m" : "", caption, tty ? "\033[0m" : "",
            (int)(w - display_width(caption)), "");
    hline("\u251c", "\u2500", "\u2524", w);
    copy = strdup(text);
    for (char *line = strtok(copy, "\r\n"); line; line = strtok(NULL, "\r\n"))
        fprintf(stderr, "\u2502 %s%*s \u2502\n", line, (int)(w - display_width(line)), "");
    free(copy);
    fprintf(stderr, "\u2502 %*s%s \u2502\n", (int)(w - display_width(buttons)), "", buttons);
    hline("\u2514", "\u2500", "\u2518", w);

    return (type & MB_TYPEMASK) == 4 ? IDYES : IDOK;
}

static WINAPI int u32_MessageBoxW(void *hwnd, const WCHAR *text, const WCHAR *caption, DWORD type)
{
    char *t = nt_utf16_to_utf8(text), *c = nt_utf16_to_utf8(caption);
    int r = u32_MessageBoxA(hwnd, t, c, type);
    free(t); free(c);
    return r;
}

static WINAPI int u32_GetSystemMetrics(int i)
{
    switch (i) {
    case 0: return 1920;   /* SM_CXSCREEN */
    case 1: return 1080;   /* SM_CYSCREEN */
    }
    return 0;
}

static WINAPI BOOL u32_MessageBeep(DWORD t) { fputc('\a', stderr); return 1; }

#define E(name) { #name, (void *)u32_##name }
const struct nt_export user32_exports[] = {
    E(MessageBoxA), E(MessageBoxW), E(GetSystemMetrics), E(MessageBeep),
    { NULL, NULL }
};
