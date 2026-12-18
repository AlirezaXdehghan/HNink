/* Loading placeholders. Five phrases of 5 to 9 words are drawn once in the reader's font,
   blurred hard, and kept. A title or comment that hasn't arrived shows one of them, picked
   by its id, so it keeps the same smudge across redraws. Drawing one is a single mask copy. */
enum { BLUR_PHRASES = 5, BLUR_TITLES = 0, BLUR_COMMENTS = 1 };

static const char *const blur_words[] = {
    "Padua", "Venice", "Genoa", "Anzali", "Rasht", "Dehghan", "Florence", "I",
    "Am", "Ali", "Veneto", "Liguria", "Gilan", "April", "1999",
};
enum { BLUR_WORDS = sizeof(blur_words) / sizeof(blur_words[0]) };

typedef struct {
    cairo_surface_t *strip[BLUR_PHRASES];
    int scale, family, bold;
} BlurSet;

static BlurSet blur_sets[2];

/* A fixed seed: the same five phrases on every start. */
static char *blur_phrase(int n) {
    guint seed = 1999u + 7919u * (guint)n;
    seed = seed * 1103515245u + 12345u;
    int count = 5 + (int)((seed >> 16) % 5);
    GString *text = g_string_new(0);
    for (int i = 0; i < count; ++i) {
        seed = seed * 1103515245u + 12345u;
        if (i) g_string_append_len(text, " ", 1);
        g_string_append_len(text, blur_words[(seed >> 16) % BLUR_WORDS], -1);
    }
    return g_string_free(text, FALSE);
}

/* One horizontal or vertical box pass over an 8-bit buffer. Its cost doesn't depend on r.
   It multiplies by a 16.16 reciprocal: older Kindle CPUs have no integer divide. */
static void blur_pass(guchar *pixels, int length, int lines, int step, int line_step,
    int r, guchar *scratch) {
    int span = 2 * r + 1;
    guint inverse = (guint)(65536.0 / span + 0.5);
    for (int line = 0; line < lines; ++line) {
        guchar *start = pixels + line * line_step;
        for (int i = 0; i < length; ++i) scratch[i] = start[i * step];
        int sum = 0;
        for (int i = -r; i <= r; ++i) sum += scratch[i < 0 ? 0 : i >= length ? length - 1 : i];
        for (int i = 0; i < length; ++i) {
            guint value = ((guint)sum * inverse + 32768u) >> 16;
            start[i * step] = (guchar)(value > 255 ? 255 : value);
            int add = i + r + 1, drop = i - r;
            sum += scratch[add >= length ? length - 1 : add] - scratch[drop < 0 ? 0 : drop];
        }
    }

}

static cairo_surface_t *blur_strip(App *app, const PangoFontDescription *font, const char *markup) {
    PangoLayout *layout = gtk_widget_create_pango_layout(app->window, 0);
    pango_layout_set_font_description(layout, font);
    pango_layout_set_markup(layout, markup, -1);
    int width = 0, height = 0;
    pango_layout_get_pixel_size(layout, &width, &height);
    /* 7px a pass for a 30px line: strong enough that no letter survives. */
    int r = (height * 2 + 4) / 9;
    if (r < 1) r = 1;
    int pad = 3 * r;
    width += 2 * pad;
    height += 2 * pad;
    cairo_surface_t *strip = cairo_image_surface_create(CAIRO_FORMAT_A8, width, height);
    cairo_t *cr = cairo_create(strip);
    cairo_move_to(cr, pad, pad);
    pango_cairo_show_layout(cr, layout);
    cairo_destroy(cr);
    g_object_unref(layout);

    cairo_surface_flush(strip);
    guchar *pixels = cairo_image_surface_get_data(strip);
    int stride = cairo_image_surface_get_stride(strip);
    guchar *scratch = g_malloc0(width > height ? width : height);
    for (int k = 0; k < 3; ++k) {
        blur_pass(pixels, width, height, 1, stride, r, scratch);
        blur_pass(pixels, height, width, stride, 1, r, scratch);
    }
    g_free(scratch);
    /* A heavy blur spreads the ink thin; doubling it brings the grey back. */
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            guchar *p = pixels + y * stride + x;
            *p = *p > 127 ? 255 : (guchar)(*p * 2);
        }
    cairo_surface_mark_dirty(strip);
    return strip;
}

/* The strips for one kind of text, rebuilt only when the font size, family or weight changes. */
static cairo_surface_t *blur_for(App *app, int kind, int id) {
    BlurSet *set = &blur_sets[kind];
    int scale = reader_scale(app, kind == BLUR_TITLES ? FEED : COMMENTS);
    if (!set->strip[0] || set->scale != scale || set->family != app->typography.family ||
        set->bold != app->typography.bold) {
        PangoFontDescription *font = content_font(app, scale, kind == BLUR_TITLES);
        for (int n = 0; n < BLUR_PHRASES; ++n) {
            if (set->strip[n]) cairo_surface_destroy(set->strip[n]);
            char *phrase = blur_phrase(n);
            char *markup = g_strdup_printf(kind == BLUR_TITLES ? "<span size='large'>%s</span>" : "%s", phrase);
            set->strip[n] = blur_strip(app, font, markup);
            g_free(markup);
            g_free(phrase);
        }
        pango_font_description_free(font);
        set->scale = scale;
        set->family = app->typography.family;
        set->bold = app->typography.bold;
    }
    return set->strip[(id < 0 ? -id : id) % BLUR_PHRASES];
}

/* A phrase wider than its row is squeezed to fit; a blur has no letters to distort. */
static void paint_blur(GtkWidget *area, cairo_t *cr) {
    cairo_surface_t *strip = g_object_get_data(G_OBJECT(area), "hn-blur");
    GtkAllocation bounds;
    gtk_widget_get_allocation(area, &bounds);
    int width = cairo_image_surface_get_width(strip);
    if (width > bounds.width && bounds.width > 0) cairo_scale(cr, (double)bounds.width / width, 1);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_mask_surface(cr, strip, 0, 0);
}

#if defined(GTK_MAJOR_VERSION) && GTK_MAJOR_VERSION >= 3
static gboolean draw_blur(GtkWidget *area, cairo_t *cr, gpointer data) {
    (void)data;
    paint_blur(area, cr);
    return FALSE;
}
#else
static gboolean draw_blur(GtkWidget *area, void *event, gpointer data) {
    (void)event;
    (void)data;
    cairo_t *cr = gdk_cairo_create(gtk_widget_get_window(area));
    GtkAllocation bounds;
    gtk_widget_get_allocation(area, &bounds);
    cairo_translate(cr, bounds.x, bounds.y);
    cairo_rectangle(cr, 0, 0, bounds.width, bounds.height);
    cairo_clip(cr);
    paint_blur(area, cr);
    cairo_destroy(cr);
    return FALSE;
}
#endif

static void release_blur(gpointer strip) {
    cairo_surface_destroy(strip);
}

static GtkWidget *blur_placeholder(App *app, int kind, int id) {
    cairo_surface_t *strip = blur_for(app, kind, id);
    GtkWidget *area = gtk_drawing_area_new();
    gtk_widget_set_has_window(area, FALSE);
    gtk_widget_set_size_request(area, 1, cairo_image_surface_get_height(strip));
    /* The widget keeps its own reference, so a font change can't free a strip on screen. */
    g_object_set_data_full(G_OBJECT(area), "hn-blur", cairo_surface_reference(strip), release_blur);
#if defined(GTK_MAJOR_VERSION) && GTK_MAJOR_VERSION >= 3
    g_signal_connect(area, "draw", G_CALLBACK(draw_blur), 0);
#else
    g_signal_connect(area, "expose-event", G_CALLBACK(draw_blur), 0);
#endif
    return area;
}
