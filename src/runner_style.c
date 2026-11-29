/*
 * runner_style.c — resolve the palette and open the font.
 *
 * Every colour name is parsed and allocated once, at start, so the drawing
 * code never touches the colour map again. That matters more here than in a
 * window manager: the launcher redraws its whole list on every key press, and
 * a name resolved per row per keystroke would be the difference between a list
 * that keeps up with a fast typist and one that does not.
 *
 * A name that cannot be resolved falls back to the launcher's own default
 * rather than to black: the default is a colour chosen to be readable against
 * the panel, and a mistyped name should leave the window legible rather than
 * paint a row in the colour of the thing behind it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "runner_style.h"

unsigned long runner_style_colour(Display *display, int screen,
                                  const char *name, unsigned long fallback) {
    if (!name || !name[0]) {
        return fallback;
    }
    Colormap cmap = DefaultColormap(display, screen);
    XColor colour;
    XColor exact;
    if (XAllocNamedColor(display, cmap, name, &colour, &exact)) {
        return colour.pixel;
    }
    return fallback;
}

/* The font, opened from the family and size the config named.
 *
 * The first attempt is family and size together — "monospace:pixelsize=13" —
 * which is what the script meant. A font that is not installed at that size
 * still has a family, so the family alone is asked for second, and the
 * launcher's own font last: three attempts, in the order that gets closest to
 * what was written, and a font that is never NULL because the server always
 * has one. */
static XftFont *open_font(Display *display, int screen,
                          const RunnerConfig *config) {
    char spec[RUNNER_TEXT_LENGTH + 32];

    if (config->font_family[0]) {
        snprintf(spec, sizeof(spec), "%s:pixelsize=%d",
                 config->font_family, config->font_size);
        XftFont *font = XftFontOpenName(display, screen, spec);
        if (font) {
            return font;
        }
        font = XftFontOpenName(display, screen, config->font_family);
        if (font) {
            return font;
        }
    }

    const char *candidates[] = {
        "monospace:pixelsize=14",
        "fixed:pixelsize=14",
        "sans:pixelsize=14",
        NULL,
    };
    for (int i = 0; candidates[i]; i++) {
        XftFont *font = XftFontOpenName(display, screen, candidates[i]);
        if (font) {
            return font;
        }
    }
    return XftFontOpenName(display, screen, "fixed");
}

static void alloc_xft_color(Display *display, Visual *visual, Colormap cmap,
                             unsigned long pixel, XftColor *out) {
    XColor xcolor;
    xcolor.pixel = pixel;
    XQueryColor(display, cmap, &xcolor);
    XRenderColor render;
    render.red = xcolor.red;
    render.green = xcolor.green;
    render.blue = xcolor.blue;
    render.alpha = 0xffff;
    if (!XftColorAllocValue(display, visual, cmap, &render, out)) {
        memset(out, 0, sizeof(*out));
    }
}

int runner_style_load(RunnerStyle *style, Display *display, int screen,
                      const RunnerConfig *config) {
    memset(style, 0, sizeof(*style));

    style->display = display;
    style->screen = screen;
    style->visual = DefaultVisual(display, screen);
    style->cmap = DefaultColormap(display, screen);
    style->draw = NULL;
    style->draw_drawable = None;

    /* The fallbacks are the launcher's own palette in pixels — the walk below
       resolves the config's names over them — so a machine that named no
       colour at all is drawn in the palette the shipped config describes. */
    unsigned long black = BlackPixel(display, screen);
    unsigned long white = WhitePixel(display, screen);

    unsigned long background = runner_style_colour(display, screen,
                                                   "#1a0b2e", black);
    unsigned long panel = runner_style_colour(display, screen, "#32143f", black);
    unsigned long edge = runner_style_colour(display, screen, "#7b2cbf", white);
    unsigned long field = runner_style_colour(display, screen, "#241033", black);
    unsigned long text = runner_style_colour(display, screen, "#e0c3fc", white);
    unsigned long muted = runner_style_colour(display, screen, "#9d7bba", white);
    unsigned long accent = runner_style_colour(display, screen, "#c77dff", white);

    style->background  = runner_style_colour(display, screen,
                                             config->background, background);
    style->panel       = runner_style_colour(display, screen,
                                             config->panel, panel);
    style->panel_edge  = runner_style_colour(display, screen,
                                             config->panel_edge, edge);
    style->field       = runner_style_colour(display, screen,
                                             config->field, field);
    style->text        = runner_style_colour(display, screen,
                                             config->text, text);
    style->text_muted  = runner_style_colour(display, screen,
                                             config->text_muted, muted);
    style->accent      = runner_style_colour(display, screen,
                                             config->accent, accent);

    alloc_xft_color(display, style->visual, style->cmap, style->background, &style->xft_background);
    alloc_xft_color(display, style->visual, style->cmap, style->panel, &style->xft_panel);
    alloc_xft_color(display, style->visual, style->cmap, style->panel_edge, &style->xft_panel_edge);
    alloc_xft_color(display, style->visual, style->cmap, style->field, &style->xft_field);
    alloc_xft_color(display, style->visual, style->cmap, style->text, &style->xft_text);
    alloc_xft_color(display, style->visual, style->cmap, style->text_muted, &style->xft_text_muted);
    alloc_xft_color(display, style->visual, style->cmap, style->accent, &style->xft_accent);

    style->font = open_font(display, screen, config);

    /* A row is as tall as a line of text plus generous breathing room, so the
       list feels lighter and easier to scan. Measured from the font rather than
       fixed, because larger fonts must grow rows with them. */
    int line = style->font ? (style->font->ascent + style->font->descent) : 16;
    style->padding = 14;
    style->row_height = line + 18;
    if (style->row_height < 30) {
        style->row_height = 30;
    }

    return 0;
}

void runner_style_free(RunnerStyle *style, Display *display) {
    Display *dpy = style->display ? style->display : display;
    if (style->draw) {
        XftDrawDestroy(style->draw);
        style->draw = NULL;
        style->draw_drawable = None;
    }
    if (dpy && style->visual) {
        XftColorFree(dpy, style->visual, style->cmap, &style->xft_background);
        XftColorFree(dpy, style->visual, style->cmap, &style->xft_panel);
        XftColorFree(dpy, style->visual, style->cmap, &style->xft_panel_edge);
        XftColorFree(dpy, style->visual, style->cmap, &style->xft_field);
        XftColorFree(dpy, style->visual, style->cmap, &style->xft_text);
        XftColorFree(dpy, style->visual, style->cmap, &style->xft_text_muted);
        XftColorFree(dpy, style->visual, style->cmap, &style->xft_accent);
    }
    if (style->font && dpy) {
        XftFontClose(dpy, style->font);
        style->font = NULL;
    }
}

int runner_style_text_width(Display *display, XftFont *font, const char *text) {
    if (!display || !font || !text) {
        return 0;
    }
    XGlyphInfo extents;
    XftTextExtentsUtf8(display, font, (const FcChar8 *)text,
                       (int)strlen(text), &extents);
    return (int)extents.xOff;
}

void runner_style_text(RunnerStyle *style, Drawable target,
                       int x, int baseline, const char *text,
                       unsigned long colour) {
    if (!style || !style->display || !style->font || !text || !*text || target == None) {
        return;
    }

    XftColor *xft_colour = NULL;
    if (colour == style->text) xft_colour = &style->xft_text;
    else if (colour == style->text_muted) xft_colour = &style->xft_text_muted;
    else if (colour == style->accent) xft_colour = &style->xft_accent;
    else if (colour == style->panel) xft_colour = &style->xft_panel;
    else if (colour == style->panel_edge) xft_colour = &style->xft_panel_edge;
    else if (colour == style->field) xft_colour = &style->xft_field;
    else if (colour == style->background) xft_colour = &style->xft_background;

    XftColor tmp;
    int tmp_allocated = 0;
    if (!xft_colour) {
        alloc_xft_color(style->display, style->visual, style->cmap, colour, &tmp);
        xft_colour = &tmp;
        tmp_allocated = 1;
    }

    if (!style->draw || style->draw_drawable != target) {
        if (style->draw) {
            XftDrawDestroy(style->draw);
            style->draw = NULL;
        }
        style->draw = XftDrawCreate(style->display, target, style->visual, style->cmap);
        style->draw_drawable = style->draw ? target : None;
    }

    if (style->draw) {
        XftDrawStringUtf8(style->draw, xft_colour, style->font, x, baseline,
                          (const FcChar8 *)text, (int)strlen(text));
    }

    if (tmp_allocated) {
        XftColorFree(style->display, style->visual, style->cmap, &tmp);
    }
}
