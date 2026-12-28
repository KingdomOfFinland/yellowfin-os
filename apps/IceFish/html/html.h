#ifndef HTML_H
#define HTML_H

typedef void (*html_write_fn)(char c);
typedef void (*html_title_fn)(const char *title);
/* Gets each <a href>. Returns a link id 0..199, or -1 to skip it. */
typedef int (*html_link_fn)(const char *href);

/* Style marks in the output stream (only sent when a link handler is set). */
#define HTML_H_ON     1
#define HTML_H_OFF    2
#define HTML_B_ON     3
#define HTML_B_OFF    4
#define HTML_A_ON     5     /* followed by one byte: id + 32 */
#define HTML_A_OFF    6

void html_set_link_handler(html_link_fn fn);

/* Convert a fetched page (UTF-8 or Latin-1) in place, before rendering. */
void html_to_cp437(char *s);

/*
 * Parse and render an HTML document.
 *
 * html:       Null-terminated HTML source
 * write:      Character output callback
 * title_out:  Optional page-title callback
 *
 * Returns 1 on success, 0 on invalid arguments.
 */

int html_render(
    const char *html,
    html_write_fn write,
    html_title_fn title_out
);

#endif