#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#ifdef HNINK_ARM_IMPORTS
#include "gtk2-imports.h"
#else
#include <gtk/gtk.h>
#endif
#include "icons.h"

/* Meson and the release build pass the version; "dev" marks a build made any other way. */
#ifndef HNINK_VERSION
#define HNINK_VERSION "dev"
#endif
#define PROJECT_URL "https://github.com/AlirezaXdehghan/HNink"

typedef enum { FEED, COMMENTS, ARTICLE, OPTIONS } Screen;
enum { BOLD_LEVELS = 5 };
typedef struct {
    int family, bold;
    int size[3];
} Typography;
enum { RETURN_TO_KINDLE_HOME = 10 };
typedef enum { SYNC, HYDRATE, LOAD_ARTICLE, LOAD_ABOUT, LOAD_LINK } Operation;

typedef struct {
    Operation operation;
    int revision, feed, id, page, size, anchor;
    gboolean fresh;
} Task;

typedef struct {
    const char *wire;
    const char *placeholder_text;
    GtkWidget *widget;
    int top, mounted_top, height, id, depth, previous, next;
    gboolean collapsed;
} CommentRow;

typedef struct {
    const char *backend, *cache;
    GtkWidget *window, *root, *stack, *header, *status, *body, *content;
    GtkWidget *left, *refresh, *options, *heading, *discussion_globe, *discussion_book;
    GtkWidget *discussion_save, *scroll_up, *footer, *previous, *next, *page_label, *back;
    /* The strip is always on screen; a tap on it lays the bar over the page. */
    GtkWidget *strip, *strip_text, *bar, *bar_space, *bar_fold, *feed_tabs, *feed_tab[7];
    gboolean bar_open;
    int root_width, root_height;
    guint root_idle;
    char *progress;
    GtkWidget *font_choice[8];
    gboolean prefetching, prefetch_due;
    GtkAdjustment *reading_position;
    GtkWidget *username_entry, *password_entry, *login_button, *keyboard, *keyboard_keys, *keyboard_entry;
    int keyboard_mode, account_story;
    guint account_watch;
    char *username;
    Screen screen;
    int revision, feed, page, pages, first_id, story, depth;
    int scroll_divisor;
    gboolean check_on_open;
    GtkWidget *distance_choice[4], *button_choice[2], *check_choice[2];
    char *discussion_pending, *update_text;
    gboolean update_shown, reading_about;
    cairo_surface_t *project_mark;
    Typography typography;
    unsigned int font_families;
    GtkWidget *typography_preview[3], *type_level[4], *type_down[4], *type_up[4];
    int comment_id[32], comment_anchor[32];
    guint discussion_watch, page_buttons_watch;
    gboolean reverse_page_buttons;
#ifdef __linux__
    guint button_orientation_watch;
    int button_revision;
    gboolean buttons_reversed;
    GString *button_steps;
#endif
    GHashTable *collapsed;
    GtkAdjustment *comment_scroll;
    GtkWidget *comment_layout;
    CommentRow *comment_rows;
    char **comment_lines;
    int comment_count, comment_width;
    guint comment_idle;
    gboolean comment_restore, comment_geometry_dirty, comment_ahead, comment_remeasure;
    double comment_offset[32];
    gboolean discussion_saved;
    char *browser_url;
    int exit_status;
    int feed_size, feed_row_height, feed_body_height;
    int tap_size, icon_size, headline_height, metadata_height, rank_width;
    PangoFontDescription *ui_font;
    guint feed_layout_idle;
    gboolean ready;
    char *last_output, *notice, *article_url, *discussion_text, *discussion_title, *updated;
    gboolean active, queued, reading_active, no_resume, refresh_due, reading_pending;
    int restore_offset;
    char *link_url, *reading_text;
    int reading_revision;
    Task pending;
} App;

typedef struct {
    App *app;
    Task task;
} ReaderJob;

static const char *feed_keys[] = {"top", "new", "best", "ask", "show", "jobs", "saved"};
static const char *feed_names[] = {"Top", "New", "Best", "Ask", "Show", "Jobs", "Saved"};
static const int text_scales[] = {74, 82, 91, 100, 112, 125, 140, 155, 175, 195, 215, 240};
static const char *font_families[] = {"System", "Serif", "Sans Serif", "Monospace", "Bookerly", "Amazon Ember", "Caecilia"};
static const char *size_labels[] = {"Feed size", "Comments size", "Article size"};
enum { FONT_COUNT = sizeof(font_families) / sizeof(font_families[0]), SYSTEM_SIZE = 3 };
static const char *scroll_distances[] = {"1 page", "1/2", "1/3", "1/4"};
static const char loading_comment[] = "…";
enum { PAGE_MARGIN = 16 };
enum { TEXT_SIZE_COUNT = sizeof(text_scales) / sizeof(text_scales[0]), FEED_MAX_STORIES = 60, LIST_INSET = 4 };
enum { SCROLL_DISTANCE_COUNT = sizeof(scroll_distances) / sizeof(scroll_distances[0]) };
enum { INLINE_COMMENT_DEPTH = 3 };

static void render(App *app, int anchor);
static gboolean strip_wanted(App *app);
static void show_if(GtkWidget *widget, gboolean visible);
static void request(App *app, Task task);
static void refresh_feed(App *app, gboolean manual);
static void load_article(GtkWidget *widget, App *app);
static void bookmark(GtkWidget *widget, App *app);
static void update_bookmark(App *app);
static void open_replies(GtkWidget *widget, App *app);
static const char *reading_link(App *app);

static void open_publisher(GtkWidget *widget, App *app);
static void clear_comment_window(App *app);
static void stop_discussion_read(App *app);
static int first_comment_at(App *app, double offset);
static void show_discussion_update(GtkWidget *, App *);
static void comment_link_clicked(GtkWidget *, App *);
static void toggle_comment(GtkWidget *, App *);
static void jump_comment(GtkWidget *, App *);

static char *decode(const char *field) {
    if (!field || !*field) return g_strdup("");
    gsize length = 0;
    guchar *raw = g_base64_decode(field, &length);
    char *text = g_strndup((const char *)raw, length);
    g_free(raw);
    if (!g_utf8_validate(text, -1, 0)) {
        g_free(text);
        return g_strdup("");
    }
    return text;
}

static int number(const char *text) {
    return (int)g_ascii_strtoll(text, 0, 10);
}

/* The strip names the page, unless there is something to report. */
static void say(App *app, const char *notice) {
    char *text = g_strdup(notice && *notice ? notice : 0);
    g_free(app->notice);
    app->notice = text;
    const char *status = text ? text : app->screen == FEED && app->updated ? app->updated : "";
    gtk_label_set_text(GTK_LABEL(app->status), status);
    if (*status || app->screen == FEED || app->screen == OPTIONS) gtk_widget_show(app->status);
    else gtk_widget_hide(app->status);
    const char *page = app->screen == FEED ? feed_names[app->feed] : app->reading_about ? "About HNink" :
        app->discussion_title ? app->discussion_title : "HNink";
    gtk_label_set_text(GTK_LABEL(app->strip_text), text ? text : app->update_shown ? app->update_text : page);
    show_if(app->strip, strip_wanted(app));
}

/* A newer discussion arrived while a complete one was on screen. Offer it instead of repainting. */
static void drop_discussion_update(App *app) {
    g_free(app->discussion_pending);
    g_free(app->update_text);
    app->discussion_pending = app->update_text = 0;
    app->update_shown = FALSE;
}

static int read_setting(App *app, const char *name, int fallback) {
    char *path = g_build_filename(app->cache, name, (void *)0);
    char *setting = 0;
    int value = fallback;
    if (g_file_get_contents(path, &setting, 0, 0)) value = number(setting);
    g_free(setting);
    g_free(path);
    return value;
}

static void put_position(GString *text, char *piece) {
    g_string_append_len(text, text->len ? " " : "", -1);
    g_string_append_len(text, piece, -1);
    g_free(piece);
}

static char *last_saved_position;

static void save_position(App *app) {
    if (app->no_resume) return;
    gboolean open = app->screen == COMMENTS || (app->screen == ARTICLE && !app->reading_about);
    GString *text = g_string_new(0);
    put_position(text, g_strdup_printf("1 %d %d %d %d", app->feed, app->page, app->first_id, open));
    if (open) {
        put_position(text, g_strdup_printf("%d %d", app->story, app->depth));
        for (int i = 0; i <= app->depth; ++i)
            put_position(text, g_strdup_printf("%d %d %d", app->comment_id[i], app->comment_anchor[i],
                (int)app->comment_offset[i]));
        /* Reading the story's own article: come back to it, at the same scroll. */
        gboolean reading = app->screen == ARTICLE && !app->link_url;
        int offset = reading && app->reading_position ? (int)gtk_adjustment_get_value(app->reading_position) : 0;
        put_position(text, g_strdup_printf("%d %d", reading, offset));
    }
    if (!last_saved_position || !g_str_equal(last_saved_position, text->str)) {
        char *path = g_build_filename(app->cache, "position", (void *)0);
        if (g_file_set_contents(path, text->str, -1, 0)) {
            g_free(last_saved_position);
            last_saved_position = g_strdup(text->str);
        }
        g_free(path);
    }
    g_string_free(text, TRUE);
}

static void forget_position(App *app) {
    g_free(last_saved_position);
    last_saved_position = 0;
    char *path = g_build_filename(app->cache, "position", (void *)0);
    g_file_set_contents(path, "", -1, 0);
    g_free(path);
}

static char *local_command(App *app, const char *command, const char *arg, int page, int size, int anchor) {
    char *page_arg = g_strdup_printf("%d", page);
    char *size_arg = g_strdup_printf("%d", size);
    char *anchor_arg = g_strdup_printf("%d", anchor);
    char *argv[] = {(char *)app->backend, (char *)app->cache, (char *)command,
                    (char *)arg, page_arg, size_arg, anchor_arg, 0};
    char *output = 0;
    int status = -1;
    gboolean started = g_spawn_sync(0, argv, 0, G_SPAWN_STDERR_TO_DEV_NULL, 0, 0, &output, 0, &status, 0);
    g_free(page_arg);
    g_free(size_arg);
    g_free(anchor_arg);
    if (!started || status != 0) {
        g_free(output);
        return 0;
    }
    return output;
}

static void reset_output(App *app) {
    g_free(app->last_output);
    app->last_output = 0;
}

static void select_screen(App *app, Screen screen) {
    int anchor = screen == FEED && app->screen == OPTIONS ? app->first_id : 0;
    app->reading_position = 0;
    stop_discussion_read(app);
    clear_comment_window(app);
    app->screen = screen;
    app->bar_open = FALSE;
    gtk_widget_hide(app->keyboard);
    app->revision++;
    save_position(app);
    reset_output(app);
    drop_discussion_update(app);
    say(app, "");
    render(app, anchor);
    if (screen == FEED && app->refresh_due) {
        app->refresh_due = FALSE;
        refresh_feed(app, FALSE);
    }
}

static GtkWidget *label(const char *text, const char *format) {
    GtkWidget *widget = gtk_label_new("");
    gtk_misc_set_alignment(GTK_MISC(widget), 0.0, 0.5);
    if (!format) {
        gtk_label_set_text(GTK_LABEL(widget), text);
    } else {
        char *escaped = g_markup_escape_text(text, -1);
        char *markup = g_strdup_printf(format, escaped);
        gtk_label_set_markup(GTK_LABEL(widget), markup);
        g_free(markup);
        g_free(escaped);
    }
    return widget;
}

static PangoFontDescription *scaled_font(const PangoFontDescription *base, int scale) {
    PangoFontDescription *font = pango_font_description_copy(base);
    int size = pango_font_description_get_size(base);
    if (size > 0 && scale != 100) {
        int scaled = size * scale / 100;
        if (pango_font_description_get_size_is_absolute(base))
            pango_font_description_set_absolute_size(font, scaled);
        else
            pango_font_description_set_size(font, scaled);
    }
    return font;
}

static PangoFontDescription *content_font(App *app, int scale, gboolean emphasized) {
    PangoFontDescription *font = scaled_font(app->ui_font, scale);
    int family = app->typography.family;
    if (family && (app->font_families & (1u << family)))
        pango_font_description_set_family(font, font_families[family]);
    if (app->typography.bold || emphasized) {
        int weight = emphasized ? 700 + 50 * app->typography.bold : 400 + 100 * app->typography.bold;
        pango_font_description_set_weight(font, weight);
    }
    return font;
}

static int reader_scale(App *app, Screen area) {
    return text_scales[app->typography.size[area]];
}

static void reader_font(App *app, GtkWidget *widget, int scale, gboolean emphasized) {
    PangoFontDescription *font = content_font(app, scale, emphasized);
    gtk_widget_modify_font(widget, font);
    pango_font_description_free(font);
}

static void measure_text(App *app, const PangoFontDescription *font, const char *markup,
    int *width, int *height) {
    PangoLayout *layout = gtk_widget_create_pango_layout(app->window, 0);
    pango_layout_set_font_description(layout, font);
    pango_layout_set_markup(layout, markup, -1);
    pango_layout_get_pixel_size(layout, width, height);
    g_object_unref(layout);
}

/* Pixel height of one line of reading text, for page-turn overlap. */
static int reader_line(App *app, Screen area) {
    PangoFontDescription *font = content_font(app, reader_scale(app, area), FALSE);
    int height = 0;
    measure_text(app, font, "HgjÅ", 0, &height);
    pango_font_description_free(font);
    return height;
}

static void measure_feed_text(App *app) {
    int scale = reader_scale(app, FEED);
    PangoFontDescription *font = content_font(app, scale, TRUE);
    measure_text(app, font, "<span size='large'>HgjÅ</span>", 0, &app->headline_height);
    pango_font_description_free(font);
    font = content_font(app, scale, FALSE);
    measure_text(app, font, "<span size='small'>HgjÅ</span>", 0, &app->metadata_height);
    measure_text(app, font, "<span size='small'>999</span>", &app->rank_width, 0);
    pango_font_description_free(font);
}

/* A minimum size. GTK2's own size request is an exact size: text larger than it is drawn over
   the neighbouring controls. */
#if defined(GTK_MAJOR_VERSION) && GTK_MAJOR_VERSION >= 3
static void at_least(GtkWidget *widget, int width, int height) {
    gtk_widget_set_size_request(widget, width, height);
}
#else
static void grow_request(GtkWidget *widget, GtkRequisition *asked, gpointer data) {
    (void)data;
    int width = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "hn-min-width"));
    int height = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "hn-min-height"));
    if (asked->width < width) asked->width = width;
    if (asked->height < height) asked->height = height;
}

static void at_least(GtkWidget *widget, int width, int height) {
    gboolean connected = g_object_get_data(G_OBJECT(widget), "hn-min-height") != 0;
    g_object_set_data(G_OBJECT(widget), "hn-min-width", GINT_TO_POINTER(width));
    g_object_set_data(G_OBJECT(widget), "hn-min-height", GINT_TO_POINTER(height > 0 ? height : 1));
    if (!connected) g_signal_connect(widget, "size-request", G_CALLBACK(grow_request), 0);
    gtk_widget_queue_resize(widget);
}
#endif

static int natural_height(GtkWidget *widget) {
#if defined(GTK_MAJOR_VERSION) && GTK_MAJOR_VERSION >= 3
    int height = 0;
    gtk_widget_get_preferred_height(widget, &height, 0);
    return height;
#else
    GtkRequisition requested;
    gtk_widget_size_request(widget, &requested);
    return requested.height;
#endif
}

/* Choices are outlined, and the current feed is underlined, as in the Kindle's own menus. */
static void decorate_control(GtkWidget *widget, cairo_t *cr, int x, int y) {
    GtkAllocation bounds;
    gtk_widget_get_allocation(widget, &bounds);
    cairo_save(cr);
    cairo_set_source_rgb(cr, 0.09, 0.09, 0.09);
    if (g_object_get_data(G_OBJECT(widget), "hn-outline")) {
        cairo_set_line_width(cr, 2);
        cairo_rectangle(cr, x + 1, y + 1, bounds.width - 2, bounds.height - 2);
        cairo_stroke(cr);
    }
    if (g_object_get_data(G_OBJECT(widget), "hn-current")) {
        cairo_rectangle(cr, x, y + bounds.height - 6, bounds.width, 6);
        cairo_fill(cr);
    }
    cairo_restore(cr);
}

/* Paint the content directly, with a local inversion on press. */
static void invert_control(GtkWidget *widget, cairo_t *cr, int x, int y) {
    GtkAllocation bounds;
    gtk_widget_get_allocation(widget, &bounds);
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_DIFFERENCE);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, x, y, bounds.width, bounds.height);
    cairo_fill(cr);
    cairo_restore(cr);
}

#if defined(GTK_MAJOR_VERSION) && GTK_MAJOR_VERSION >= 3
static gboolean draw_control(GtkWidget *widget, cairo_t *cr, gpointer data) {
    (void)data;
    GtkWidget *child = gtk_bin_get_child(GTK_BIN(widget));
    if (child) gtk_container_propagate_draw(GTK_CONTAINER(widget), child, cr);
    decorate_control(widget, cr, 0, 0);
    if (g_object_get_data(G_OBJECT(widget), "hn-selected") || g_object_get_data(G_OBJECT(widget), "hn-pressed"))
        invert_control(widget, cr, 0, 0);
    return TRUE;
}
#else
static gboolean expose_control(GtkWidget *widget, GdkEventExpose *event, gpointer data) {
    (void)data;
    GtkWidget *child = gtk_bin_get_child(GTK_BIN(widget));
    if (child) gtk_container_propagate_expose(GTK_CONTAINER(widget), child, event);
    GtkAllocation bounds;
    gtk_widget_get_allocation(widget, &bounds);
    cairo_t *cr = gdk_cairo_create(event->window);
    gdk_cairo_region(cr, event->region);
    cairo_clip(cr);
    decorate_control(widget, cr, bounds.x, bounds.y);
    if (g_object_get_data(G_OBJECT(widget), "hn-selected") || g_object_get_data(G_OBJECT(widget), "hn-pressed"))
        invert_control(widget, cr, bounds.x, bounds.y);
    cairo_destroy(cr);
    return TRUE;
}
#endif

/* The press paints at once. The release only queues a redraw, so it lands in the same
   e-ink update as whatever the tap changed instead of a separate refresh. */
static void control_released(GtkWidget *widget, gpointer data) {
    (void)data;
    g_object_set_data(G_OBJECT(widget), "hn-pressed", 0);
    gtk_widget_queue_draw(widget);
}

static void control_pressed(GtkWidget *widget, gpointer data) {
    (void)data;
    g_object_set_data(G_OBJECT(widget), "hn-pressed", GINT_TO_POINTER(1));
    gtk_widget_queue_draw(widget);
    void *window = gtk_widget_get_window(widget);
    if (window) gdk_window_process_updates(window, FALSE);
}

static GtkWidget *button(const char *text, GCallback callback, App *app, int value) {
    GtkWidget *widget = gtk_button_new_with_label(text);
    g_object_set_data(G_OBJECT(widget), "hn-value", GINT_TO_POINTER(value));
    if (callback) g_signal_connect(widget, "clicked", callback, app);
    g_signal_connect(widget, "pressed", G_CALLBACK(control_pressed), 0);
    g_signal_connect(widget, "released", G_CALLBACK(control_released), 0);
    gtk_button_set_relief(GTK_BUTTON(widget), GTK_RELIEF_NONE);
#if defined(GTK_MAJOR_VERSION) && GTK_MAJOR_VERSION >= 3
    g_signal_connect(widget, "draw", G_CALLBACK(draw_control), 0);
#else
    g_signal_connect(widget, "expose-event", G_CALLBACK(expose_control), 0);
#endif
    at_least(widget, 0, app->tap_size);
    return widget;
}

static GtkWidget *action(Icon icon, const char *name, GCallback callback, App *app, int value) {
    GtkWidget *widget = button("", callback, app, value);
    gtk_widget_destroy(gtk_bin_get_child(GTK_BIN(widget)));
    gtk_container_add(GTK_CONTAINER(widget), icon_widget(icon, app->icon_size));
    at_least(widget, app->tap_size, app->tap_size);
    if (name) action_name(widget, name);
    return widget;
}

static int value_of(GtkWidget *widget) {
    return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "hn-value"));
}

static void clear_content(App *app, gboolean equal_rows) {
    if (app->content) gtk_widget_destroy(app->content);
    app->content = gtk_vbox_new(equal_rows, equal_rows ? 0 : 10);
    gtk_box_pack_start(GTK_BOX(app->body), app->content, TRUE, TRUE, 0);
}

/* GTK2 labels can't ask for more height when they wrap, so a wrapped label starts at the width
   of the page and follows the width it is given. Otherwise its second line paints over the
   control below it. */
static void wrapped_label_allocated(GtkWidget *widget, GtkAllocation *area, gpointer data) {
    (void)data;
    int width = 0;
    gtk_widget_get_size_request(widget, &width, 0);
    if (area->width > 1 && width != area->width) gtk_widget_set_size_request(widget, area->width, -1);
}

static int body_width(App *app) {
    GtkAllocation bounds;
    gtk_widget_get_allocation(app->body, &bounds);
    return bounds.width;
}

static void wrap(App *app, GtkWidget *widget) {
    /* Leaves room for the list inset and a scrollbar. */
    int width = body_width(app) - app->tap_size;
    if (width > app->tap_size) gtk_widget_set_size_request(widget, width, -1);
    g_signal_connect(widget, "size-allocate", G_CALLBACK(wrapped_label_allocated), 0);
    gtk_label_set_line_wrap(GTK_LABEL(widget), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(widget), PANGO_WRAP_WORD_CHAR);
}

static void message(App *app, const char *text) {
    GtkWidget *widget = label(text, 0);
    wrap(app, widget);
    gtk_box_pack_start(GTK_BOX(app->content), widget, FALSE, TRUE, 12);
}

/* Page content has windows of its own, and the newest one lands on top of the bar. */
static void raise_bar(App *app) {
    void *window = gtk_widget_get_window(app->bar);
    if (window && (app->bar_open || app->screen == OPTIONS)) gdk_window_raise(window);
}

static void show_if(GtkWidget *widget, gboolean visible) {
    if (visible) gtk_widget_show(widget);
    else gtk_widget_hide(widget);
}

/* The title strip opens the menu bar, which only the feed has. On a story it appears just to
   carry a notice or an offer of newer comments. */
static gboolean strip_wanted(App *app) {
    if (app->screen == OPTIONS) return FALSE;
    if (app->screen == FEED) return TRUE;
    return app->update_shown || (app->notice && *app->notice);
}

static void show_bar(App *app) {
    gboolean settings = app->screen == OPTIONS;
    show_if(app->bar_fold, !settings);
    show_if(app->bar, settings || app->bar_open);
    raise_bar(app);
    /* Settings isn't a reading page: its bar stays, above the content instead of over it. */
    if (settings) gtk_widget_set_size_request(app->bar_space, -1, natural_height(app->bar));
    show_if(app->bar_space, settings);
    show_if(app->strip, strip_wanted(app));
}

static void close_bar(App *app) {
    if (!app->bar_open) return;
    app->bar_open = FALSE;
    show_bar(app);
}

static void fold_bar(GtkWidget *widget, App *app) {
    (void)widget;
    close_bar(app);
}

static void strip_tapped(GtkWidget *widget, App *app) {
    if (app->update_shown) {
        show_discussion_update(widget, app);
        return;
    }
    if (app->screen != FEED) return;
    app->bar_open = TRUE;
    show_bar(app);
}

static void mark_feed_tab(App *app) {
    for (int i = 0; i < 7; ++i) {
        g_object_set_data(G_OBJECT(app->feed_tab[i]), "hn-current", GINT_TO_POINTER(i == app->feed));
        gtk_widget_queue_draw(app->feed_tab[i]);
    }
}

static void header(App *app) {
    gboolean feed = app->screen == FEED;
    gboolean discussion = app->screen == COMMENTS;
    gboolean scrolling = discussion || app->screen == ARTICLE;
    const char *title = app->screen == OPTIONS ? "Settings" : app->reading_about ? "About HNink" : "HNink";
    if (scrolling && !app->reading_about && app->discussion_title) {
        gtk_label_set_text(GTK_LABEL(app->heading), app->discussion_title);
        gtk_widget_set_tooltip_text(app->heading, app->discussion_title);
    } else {
        char *markup = g_strdup_printf("<span size='x-large' weight='bold'>%s</span>", title);
        gtk_label_set_markup(GTK_LABEL(app->heading), markup);
        g_free(markup);
        gtk_widget_set_tooltip_text(app->heading, 0);
    }
    if (scrolling || feed) reader_font(app, app->heading, 100, TRUE);
    else gtk_widget_modify_font(app->heading, app->ui_font);
    show_if(app->discussion_book, discussion && app->article_url && *app->article_url);
    /* The globe appears only once the reader is open, not on the discussion. */
    const char *page_link = app->screen == ARTICLE ? reading_link(app) : 0;
    show_if(app->discussion_globe, page_link && *page_link);
    if (discussion) update_bookmark(app);
    show_if(app->discussion_save, discussion);
    action_name(app->left, feed ? "Back to Kindle Home" : "Back");
    show_if(app->refresh, feed);
    show_if(app->options, feed);
    show_if(app->feed_tabs, feed);
    mark_feed_tab(app);
    GtkWidget *forward = gtk_bin_get_child(GTK_BIN(app->next));
    g_object_set_data(G_OBJECT(forward), "hn-icon", GINT_TO_POINTER(scrolling ? ICON_DOWN : ICON_NEXT));
    gtk_widget_queue_draw(forward);
    action_name(app->next, scrolling ? "Scroll down" : "Next page");
    if (scrolling) gtk_widget_set_sensitive(app->scroll_up, FALSE);
    show_if(app->scroll_up, scrolling);
    show_if(app->back, scrolling);
    show_if(app->previous, feed);
    show_bar(app);
}

/* Only a real change, because setting a label lays out the whole window again. */
static void set_progress(App *app, char *text) {
    if (!app->progress || !g_str_equal(app->progress, text)) gtk_label_set_text(GTK_LABEL(app->page_label), text);
    g_free(app->progress);
    app->progress = text;
}

static void pagination(App *app, int page, int pages, gboolean visible) {
    if (!visible) {
        /* The footer holds the way back, so it stays while a page loads. */
        set_progress(app, g_strdup(""));
        gtk_widget_set_sensitive(app->next, FALSE);
        show_if(app->footer, app->screen != OPTIONS);
        return;
    }
    set_progress(app, g_strdup_printf("%d / %d", page, pages));
    gtk_widget_set_sensitive(app->previous, page > 1);
    gtk_widget_set_sensitive(app->next, page < pages);
    gtk_widget_show(app->footer);
}

static void update_scroll_controls(GtkAdjustment *scroll, App *app) {
    double offset = gtk_adjustment_get_value(scroll);
    double viewport = gtk_adjustment_get_page_size(scroll);
    double end = gtk_adjustment_get_upper(scroll) - viewport;
    gtk_widget_set_sensitive(app->scroll_up, viewport > 1 && offset > 1);
    gtk_widget_set_sensitive(app->next, viewport > 1 && offset < end - 1);
    if (viewport <= 1) return;
    if (app->screen == COMMENTS && app->comment_count) {
        int at = offset < end - 1 ? first_comment_at(app, offset) + 1 : app->comment_count;
        set_progress(app, g_strdup_printf("%d / %d", at, app->comment_count));
    } else if (app->screen == ARTICLE) {
        set_progress(app, end > 1 ? g_strdup_printf("%d%%", (int)(100 * offset / end)) : g_strdup(""));
    }
}

static void show_scroll_controls(App *app, GtkAdjustment *scroll) {
    update_scroll_controls(scroll, app);
    gtk_widget_show(app->footer);
}

/* Rules go between stories only: the rail above and the footer below already frame the list. */
#include "blur.h"

static GtkWidget *feed_row(App *app, const char *const *fields, gboolean divider) {
    int id = number(fields[0]);
    GtkWidget *row = gtk_hbox_new(FALSE, 2);
    GtkWidget *story_button = button("", G_CALLBACK(open_replies), app, id);
    action_name(story_button, *fields[2] ? fields[2] : "Loading story");
    gtk_widget_destroy(gtk_bin_get_child(GTK_BIN(story_button)));
    GtkWidget *rank = label(fields[1], "<span foreground='#333333' size='small'>%s</span>");
    int scale = reader_scale(app, FEED);
    reader_font(app, rank, scale, FALSE);
    gtk_misc_set_alignment(GTK_MISC(rank), 0.5, 0.5);
    gtk_widget_set_size_request(rank, app->rank_width + 6, app->metadata_height);
    gtk_box_pack_start(GTK_BOX(row), rank, FALSE, TRUE, 0);
    GtkWidget *center = gtk_alignment_new(0, 0.5, 1, 0);
    GtkWidget *copy = gtk_vbox_new(FALSE, 2);
    /* A story the backend hasn't fetched yet comes with no title: show a blurred one. */
    if (*fields[2]) {
        GtkWidget *title = label(fields[2], "<span size='large'>%s</span>");
        reader_font(app, title, scale, !*fields[4]);
        gtk_widget_set_size_request(title, -1, app->headline_height);
        gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
        gtk_box_pack_start(GTK_BOX(copy), title, FALSE, TRUE, 0);
    } else {
        gtk_box_pack_start(GTK_BOX(copy), blur_placeholder(app, BLUR_TITLES, id), FALSE, TRUE, 0);
    }
    if (*fields[3]) {
        GtkWidget *meta = label(fields[3], "<span foreground='#333333' size='small'>%s</span>");
        reader_font(app, meta, scale, FALSE);
        gtk_widget_set_size_request(meta, -1, app->metadata_height);
        gtk_label_set_ellipsize(GTK_LABEL(meta), PANGO_ELLIPSIZE_END);
        gtk_box_pack_start(GTK_BOX(copy), meta, FALSE, TRUE, 0);
    }
    gtk_container_set_border_width(GTK_CONTAINER(copy), 4);
    gtk_container_add(GTK_CONTAINER(center), copy);
    gtk_box_pack_start(GTK_BOX(row), center, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(story_button), row);
    GtkWidget *entry = gtk_vbox_new(FALSE, 0);
    if (divider) gtk_box_pack_start(GTK_BOX(entry), gtk_hseparator_new(), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(entry), story_button, TRUE, TRUE, 0);
    return entry;
}

static int measure_feed_row(App *app) {
    measure_feed_text(app);
    const char *sample[] = {"0", "99", "Typography", "example.com · 99 points · 99 comments · 2h", ""};
    GtkWidget *probe = feed_row(app, sample, TRUE);
    gtk_box_pack_start(GTK_BOX(app->body), probe, FALSE, FALSE, 0);
    gtk_widget_show_all(probe);
    int height = natural_height(probe);
    gtk_widget_destroy(probe);
    /* Two measured lines, their gap, insets, and room for the GTK theme. */
    int text_height = app->headline_height + app->metadata_height + 16;
    return height > text_height ? height : text_height;
}

static int fit_feed(App *app) {
    if (!app->feed_row_height) app->feed_row_height = measure_feed_row(app);
    int available = app->feed_body_height - 2 * LIST_INSET;
    int count = 1;
    while (count < FEED_MAX_STORIES && (count + 1) * app->feed_row_height <= available) count++;
    return count;
}

static void hydrate_feed_page(App *app) {
    if (app->feed != 6) request(app, (Task){HYDRATE, app->revision, app->feed, 0, app->page, app->feed_size, 0, FALSE});
}

static gboolean reflow_feed(gpointer data) {
    App *app = data;
    app->feed_layout_idle = 0;
    if (app->screen != FEED) return FALSE;
    int count = fit_feed(app);
    if (count != app->feed_size) {
        int anchor = app->first_id;
        app->feed_size = count;
        app->revision++;
        render(app, anchor);
        hydrate_feed_page(app);
    }
    return FALSE;
}

static void feed_body_allocated(GtkWidget *widget, GtkAllocation *bounds, App *app) {
    (void)widget;
    if (app->screen != FEED || app->feed_body_height == bounds->height) return;
    app->feed_body_height = bounds->height;
    if (app->ready && !app->feed_layout_idle) app->feed_layout_idle = g_idle_add(reflow_feed, app);
}

static void thread_link(GtkWidget *list, App *app, int id, int replies) {
    GtkWidget *link = button("Read thread  ›", G_CALLBACK(open_replies), app, id);
    char *name = g_strdup_printf("Read thread, %d %s", replies, replies == 1 ? "reply" : "replies");
    action_name(link, name);
    g_free(name);
    GtkWidget *left = gtk_alignment_new(0, 0.5, 0, 0);
    gtk_container_add(GTK_CONTAINER(left), link);
    gtk_box_pack_start(GTK_BOX(list), left, FALSE, TRUE, 0);
}

#include "discussion.h"

static GtkWidget *scroll_body(App *app) {
    GtkWidget *scroll = gtk_scrolled_window_new(0, 0);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_box_pack_start(GTK_BOX(app->body), scroll, TRUE, TRUE, 0);
    GtkWidget *viewport = gtk_viewport_new(0, 0);
    gtk_viewport_set_shadow_type(GTK_VIEWPORT(viewport), GTK_SHADOW_NONE);
    gtk_widget_set_name(viewport, "hnink-paper");
    gtk_container_add(GTK_CONTAINER(scroll), viewport);
    app->content = scroll;
    GtkWidget *list = gtk_vbox_new(FALSE, 12);
    gtk_container_set_border_width(GTK_CONTAINER(list), LIST_INSET);
    gtk_container_add(GTK_CONTAINER(viewport), list);
    return list;
}

static void render_list(App *app, char *output, gboolean comments) {
    if (!output) output = g_strdup("");
    if (!comments && g_str_has_prefix(output, "page\t")) {
        char **page_header = g_strsplit(output, "\n", 2);
        char **fields = g_strsplit(page_header[0], "\t", 5);
        if (g_strv_length(fields) == 5) {
            char *stamp = decode(fields[3]);
            g_free(app->updated);
            app->updated = *stamp ? g_strdup_printf("Updated %s", stamp) : 0;
            g_free(stamp);
            say(app, app->notice);
            char *without_stamp = g_strdup_printf("page\t%s\t%s\t\t\n%s",
                fields[1], fields[2], page_header[1] ? page_header[1] : "");
            g_free(output);
            output = without_stamp;
        }
        g_strfreev(fields);
        g_strfreev(page_header);
    }
    if (app->last_output && g_str_equal(app->last_output, output)) {
        g_free(output);
        return;
    }
    if (comments) remember_comment_position(app);
    reset_output(app);
    app->last_output = output;
    if (comments) {
        mount_discussion(app, output);
        return;
    }
    if (app->content) gtk_widget_destroy(app->content);
    app->content = 0;
    GtkWidget *list = scroll_body(app);
    GtkWidget *scroll = app->content;
    app->content = list;
    int count = 0, page = 1, pages = 1;
    GtkWidget *rows_box = gtk_vbox_new(FALSE, 0);
    gtk_box_pack_start(GTK_BOX(app->content), rows_box, FALSE, TRUE, 0);
    app->content = rows_box;
    app->first_id = 0;
    char **lines = g_strsplit(output, "\n", -1);
    for (int n = 0; lines[n] && *lines[n]; n++) {
        char **parts = g_strsplit(lines[n], "\t", -1);
        if (g_str_equal(parts[0], "page") && g_strv_length(parts) == 5) {
            char *page_text = decode(parts[1]);
            char *pages_text = decode(parts[2]);
            page = number(page_text);
            pages = number(pages_text);
            g_free(page_text);
            g_free(pages_text);
        } else if (g_str_equal(parts[0], "row") && g_strv_length(parts) == 6) {
            const char *fields[5];
            for (int i = 0; i < 5; i++) fields[i] = decode(parts[i + 1]);
            if (!app->first_id) app->first_id = number(fields[0]);
            GtkWidget *entry = feed_row(app, fields, count > 0);
            gtk_widget_set_size_request(entry, -1, app->feed_row_height);
            gtk_box_pack_start(GTK_BOX(app->content), entry, FALSE, TRUE, 0);
            for (int i = 0; i < 5; i++) g_free((char *)fields[i]);
            count++;
        }
        g_strfreev(parts);
    }
    g_strfreev(lines);
    if (!count) {
        if (app->feed == 6) message(app, "Saved stories appear here. Open a story and tap the bookmark.");
        else message(app, "No stories cached yet. Connect to Wi-Fi and tap Refresh.");
    }
    app->page = page;
    app->pages = pages;
    app->content = scroll;
    gtk_widget_show_all(scroll);
    pagination(app, page, pages, TRUE);
}

static void toggle_comment(GtkWidget *widget, App *app) {
    int id = value_of(widget);
    if (!app->last_output || id <= 0) return;
    gpointer key = GINT_TO_POINTER(id);
    if (!g_hash_table_remove(app->collapsed, key)) g_hash_table_insert(app->collapsed, key, key);
    char *snapshot = g_strdup(app->last_output);
    reset_output(app);
    render_list(app, snapshot, TRUE);
}

#include "discussion-io.h"

/* The reader shows either the story's article or, from Settings, the project page. */
static char *cached_reading(App *app) {
    if (app->link_url) return local_command(app, "cached-link", app->link_url, 0, 0, 0);
    if (app->reading_about) return local_command(app, "cached-about", "0", 0, 0, 0);
    char *id = g_strdup_printf("%d", app->story);
    char *output = local_command(app, "cached-article", id, 0, 0, 0);
    g_free(id);
    return output;
}

static const char *reading_link(App *app) {
    return app->link_url ? app->link_url : app->reading_about ? PROJECT_URL : app->article_url;
}

static void open_reader(App *app) {
    char *offline = cached_reading(app);
    /* While the page downloads, don't offer the browser fallback: it would flash up and vanish. */
    app->reading_pending = !offline;
    g_free(app->reading_text);
    app->reading_text = offline;
    select_screen(app, ARTICLE);
    if (!offline) {
        say(app, app->link_url ? "Downloading the page…" : app->reading_about ? "Downloading the project page…" : "Downloading the publisher page…");
        request(app, (Task){app->link_url ? LOAD_LINK : app->reading_about ? LOAD_ABOUT : LOAD_ARTICLE, app->revision, 0, app->story, 0, 0, 0, FALSE});
    }
}

static void set_link(App *app, const char *url) {
    g_free(app->link_url);
    app->link_url = g_strdup(url);
}

static void load_article(GtkWidget *widget, App *app) {
    (void)widget;
    remember_comment_position(app);
    app->reading_about = FALSE;
    set_link(app, 0);
    open_reader(app);
}

static void load_about(GtkWidget *widget, App *app) {
    (void)widget;
    app->reading_about = TRUE;
    set_link(app, 0);
    open_reader(app);
}

#include "account.h"

static void bookmark(GtkWidget *widget, App *app) {
    (void)widget;
    /* Saved is always local, so the Saved feed lists every bookmark. Signed in, saving
       also adds the story to Hacker News Favorites. */
    if (app->account_watch) return;
    char *id = g_strdup_printf("%d", app->story);
    char *result = local_command(app, "bookmark", id, 0, 0, 0);
    if (result) {
        app->discussion_saved = !app->discussion_saved;
        g_free(result);
        if (app->discussion_saved) {
            char *argv[] = {(char *)app->backend, (char *)app->cache, "offline", id, 0};
            GPid pid;
            if (g_spawn_async(0, argv, 0, G_SPAWN_DO_NOT_REAP_CHILD |
                G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, 0, 0, &pid, 0))
                g_child_watch_add(pid, reap_child, 0);
        }
        if (app->discussion_saved && app->username) start_account_request(app, "favorite", id, 0);
        else if (!app->discussion_saved && app->username)
            say(app, "Removed from Saved. It stays in your Hacker News Favorites.");
    } else say(app, "Couldn’t save the story.");
    g_free(id);
    update_bookmark(app);
}

static void link_dialog(App *app, const char *address) {
    GtkWidget *dialog = gtk_dialog_new_with_buttons("Publisher link", GTK_WINDOW(app->window),
        GTK_DIALOG_MODAL, (const char *)0, (void *)0);
    gtk_dialog_add_action_widget(GTK_DIALOG(dialog), action(ICON_ARROW_LEFT, "Close publisher link", 0, app, 0), GTK_RESPONSE_CLOSE);
    GtkWidget *link = label(address, 0);
    wrap(app, link);
    gtk_label_set_selectable(GTK_LABEL(link), TRUE);
    gtk_widget_set_size_request(link, 350, -1);
    gtk_container_set_border_width(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), 16);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), link, TRUE, TRUE, 0);
    gtk_widget_show_all(dialog);
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
}

static void show_link(GtkWidget *widget, App *app) {
    (void)widget;
    const char *link = reading_link(app);
    if (link && *link) link_dialog(app, link);
}

static void browser_finished(GPid pid, gint status, gpointer data) {
    App *app = data;
    g_spawn_close_pid(pid);
    char *url = app->browser_url;
    app->browser_url = 0;
    if (status != 0 && url) {
        say(app, "Browser unavailable. Here is the link.");
        link_dialog(app, url);
    }
    g_free(url);
}

static void launch_browser(App *app, const char *url) {
    if (app->browser_url || !url || !*url) return;
    if (app->screen == COMMENTS) remember_comment_position(app);
    save_position(app);
    app->browser_url = g_strdup(url);
    char *argv[] = {(char *)app->backend, (char *)app->cache, "open-url", app->browser_url, 0};
    GPid pid = 0;
    gboolean started = g_spawn_async(0, argv, 0, G_SPAWN_DO_NOT_REAP_CHILD |
        G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, 0, 0, &pid, 0);
    if (started) {
        g_child_watch_add(pid, browser_finished, app);
    } else {
        g_free(app->browser_url);
        app->browser_url = 0;
        say(app, "Couldn’t start the browser.");
    }
}

static void open_publisher(GtkWidget *widget, App *app) {
    (void)widget;
    launch_browser(app, reading_link(app));
}

static void comment_link_clicked(GtkWidget *widget, App *app) {
    const char *url = g_object_get_data(G_OBJECT(widget), "hn-url");
    if (!url || !*url) return;
    remember_comment_position(app);
    app->reading_about = FALSE;
    set_link(app, url);
    open_reader(app);
}

typedef struct {
    App *app;
    GtkAdjustment *scroll;
    int offset, tries;
} ScrollRestore;

/* The text view only knows its height after layout, so retry briefly until the offset fits. */
static gboolean restore_scroll_step(gpointer data) {
    ScrollRestore *job = data;
    App *app = job->app;
    if (app->screen != ARTICLE || app->reading_position != job->scroll || ++job->tries > 30) {
        app->restore_offset = 0;
        g_free(job);
        return FALSE;
    }
    double room = gtk_adjustment_get_upper(job->scroll) - gtk_adjustment_get_page_size(job->scroll);
    if (room < 1) return TRUE;
    gtk_adjustment_set_value(job->scroll, job->offset < room ? job->offset : room);
    app->restore_offset = 0;
    g_free(job);
    return FALSE;
}

static void restore_reading_scroll(App *app, GtkAdjustment *scroll) {
    ScrollRestore *job = g_malloc0(sizeof(*job));
    job->app = app;
    job->scroll = scroll;
    job->offset = app->restore_offset;
    g_timeout_add(100, restore_scroll_step, job);
}

static void render_article(App *app) {
    app->reading_position = 0;
    char *output = app->reading_text ? app->reading_text : cached_reading(app);
    app->reading_text = 0;
    if (app->content) gtk_widget_destroy(app->content);
    if (output && g_str_has_prefix(output, "article\t")) {
        GtkWidget *scroll = gtk_scrolled_window_new(0, 0);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_box_pack_start(GTK_BOX(app->body), scroll, TRUE, TRUE, 0);
        app->content = scroll;
        char *text = decode(g_strchomp(output + 8));
        GtkWidget *reader = gtk_text_view_new();
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(reader), GTK_WRAP_WORD_CHAR);
        gtk_text_view_set_editable(GTK_TEXT_VIEW(reader), FALSE);
        gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(reader), FALSE);
        reader_font(app, reader, reader_scale(app, ARTICLE), FALSE);
        gtk_text_view_set_left_margin(GTK_TEXT_VIEW(reader), 12);
        gtk_text_view_set_right_margin(GTK_TEXT_VIEW(reader), 12);
        gtk_text_view_set_pixels_below_lines(GTK_TEXT_VIEW(reader), 4);
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(reader)), text, -1);
        gtk_container_add(GTK_CONTAINER(scroll), reader);
        app->reading_position = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
        g_signal_connect(app->reading_position, "changed", G_CALLBACK(update_scroll_controls), app);
        g_signal_connect(app->reading_position, "value-changed", G_CALLBACK(update_scroll_controls), app);
        g_free(text);
    } else {
        app->content = 0;
        clear_content(app, FALSE);
        if (app->reading_pending) {
            message(app, "Downloading the page…");
            g_free(output);
            gtk_widget_show_all(app->content);
            pagination(app, 1, 1, FALSE);
            return;
        }
        message(app, "Couldn’t get readable text for this page. "
            "Open it in the Kindle browser or show its link.");
        GtkWidget *choices = gtk_hbox_new(TRUE, 8);
        gtk_box_pack_start(GTK_BOX(choices), button("Open in browser", G_CALLBACK(open_publisher), app, 0), TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(choices), button("Show link", G_CALLBACK(show_link), app, 0), TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(app->content), choices, FALSE, TRUE, 0);
    }
    g_free(output);
    gtk_widget_show_all(app->content);
    if (app->reading_position) show_scroll_controls(app, app->reading_position);
    else pagination(app, 1, 1, FALSE);
    if (app->reading_position && app->restore_offset > 0) {
        restore_reading_scroll(app, app->reading_position);
    }
}

static void choose_feed(GtkWidget *widget, App *app) {
    int feed = value_of(widget);
    if (feed == app->feed || app->screen != FEED) {
        close_bar(app);
        return;
    }
    app->page = 1;
    app->first_id = 0;
    app->feed = feed;
    g_free(app->updated);
    app->updated = 0;
    app->feed_size = fit_feed(app);
    select_screen(app, FEED);
    if (app->feed != 6 && app->check_on_open) refresh_feed(app, FALSE);
}

/* One row of feeds, or two when the system font is too large for one. */
static GtkWidget *make_feed_tabs(App *app, int width) {
    int wanted = 0;
    for (int i = 0; i < 7; ++i) {
        int text = 0;
        measure_text(app, app->ui_font, feed_names[i], &text, 0);
        wanted += text + app->icon_size * 2 / 3;
    }
    int columns = wanted > width ? 4 : 7;
    GtkWidget *rows = gtk_vbox_new(FALSE, 4);
    GtkWidget *row = 0;
    for (int i = 0; i < 7; ++i) {
        if (i == 0 || i == columns) {
            row = gtk_hbox_new(columns == 4, 4);
            gtk_box_pack_start(GTK_BOX(rows), row, FALSE, TRUE, 0);
        }
        app->feed_tab[i] = button(feed_names[i], G_CALLBACK(choose_feed), app, i);
        gtk_box_pack_start(GTK_BOX(row), app->feed_tab[i], TRUE, TRUE, 0);
    }
    return rows;
}

static gboolean save_setting(App *app, const char *name, int value) {
    char *path = g_build_filename(app->cache, name, (void *)0);
    char *setting = g_strdup_printf("%d", value);
    gboolean saved = g_file_set_contents(path, setting, -1, 0);
    g_free(setting);
    g_free(path);
    say(app, saved ? "" : "Couldn’t save the setting.");
    return saved;
}

/* Repaint only the options in one group, so Settings keeps its scroll position. */
static void select_choice(GtkWidget **group, int count, GtkWidget *chosen) {
    for (int i = 0; i < count; ++i) {
        if (!group[i]) continue;
        g_object_set_data(G_OBJECT(group[i]), "hn-selected", GINT_TO_POINTER(group[i] == chosen));
        gtk_widget_queue_draw(group[i]);
    }
}

static void choose_page_buttons(GtkWidget *widget, App *app) {
    gboolean reversed = value_of(widget) != 0;
    if (reversed == app->reverse_page_buttons || !save_setting(app, "reverse-page-buttons", reversed)) return;
    app->reverse_page_buttons = reversed;
    select_choice(app->button_choice, 2, widget);
}

static void choose_scroll_distance(GtkWidget *widget, App *app) {
    int divisor = value_of(widget);
    if (divisor == app->scroll_divisor || !save_setting(app, "scroll-distance", divisor)) return;
    app->scroll_divisor = divisor;
    select_choice(app->distance_choice, SCROLL_DISTANCE_COUNT, widget);
}

static void choose_check_on_open(GtkWidget *widget, App *app) {
    gboolean check = value_of(widget) != 0;
    if (check == app->check_on_open || !save_setting(app, "check-on-open", check)) return;
    app->check_on_open = check;
    select_choice(app->check_choice, 2, widget);
}

static GtkWidget *setting_choice(const char *text, GCallback callback, App *app, int value, gboolean selected) {
    GtkWidget *choice = button(text, callback, app, value);
    g_object_set_data(G_OBJECT(choice), "hn-selected", GINT_TO_POINTER(selected));
    g_object_set_data(G_OBJECT(choice), "hn-outline", GINT_TO_POINTER(1));
    return choice;
}

/* One quiet line closing Settings. The whole row opens the project page in the reader. */
static void render_credit(App *app) {
    GtkWidget *credit = button("", G_CALLBACK(load_about), app, 0);
    gtk_widget_destroy(gtk_bin_get_child(GTK_BIN(credit)));
    action_name(credit, "HNink " HNINK_VERSION ", AlirezaXdehghan/HNink on GitHub");
    GtkWidget *row = gtk_hbox_new(FALSE, 6);
    gtk_box_pack_start(GTK_BOX(row), label("HNink " HNINK_VERSION "  ·", "<span size='small' foreground='#333333'>%s</span>"),
        FALSE, FALSE, 0);
    if (app->project_mark) {
        GtkWidget *mark = icon_widget(ICON_IMAGE, app->icon_size / 2);
        g_object_set_data(G_OBJECT(mark), "hn-image", app->project_mark);
        gtk_box_pack_start(GTK_BOX(row), mark, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(row), label("AlirezaXdehghan/HNink", "<span size='small' foreground='#333333'>%s</span>"),
        FALSE, FALSE, 0);
    GtkWidget *center = gtk_alignment_new(0.5, 0.5, 0, 0);
    gtk_container_add(GTK_CONTAINER(center), row);
    gtk_container_add(GTK_CONTAINER(credit), center);
    gtk_box_pack_start(GTK_BOX(app->content), credit, FALSE, TRUE, 16);
}

static void section(App *app, const char *title) {
    GtkWidget *widget = label(title, "<span weight='bold'>%s</span>");
    gtk_box_pack_start(GTK_BOX(app->content), widget, FALSE, TRUE, 6);
}

static GtkWidget *choice_row(App *app, const char *title) {
    message(app, title);
    GtkWidget *row = gtk_hbox_new(TRUE, 8);
    gtk_box_pack_start(GTK_BOX(app->content), row, FALSE, TRUE, 0);
    return row;
}

#include "typography.h"
#include "update.h"

static void render_options(App *app) {
    if (app->content) gtk_widget_destroy(app->content);
    GtkWidget *list = scroll_body(app);
    GtkWidget *scroll = app->content;
    app->content = list;
    section(app, "Text");
    render_typography(app);
    gtk_box_pack_start(GTK_BOX(list), gtk_hseparator_new(), FALSE, TRUE, 0);

    section(app, "Reading");
    GtkWidget *distances = choice_row(app, "Scroll distance");
    for (int divisor = SCROLL_DISTANCE_COUNT; divisor >= 1; --divisor) {
        GtkWidget *choice = setting_choice(scroll_distances[divisor - 1], G_CALLBACK(choose_scroll_distance),
            app, divisor, divisor == app->scroll_divisor);
        app->distance_choice[divisor - 1] = choice;
        gtk_box_pack_start(GTK_BOX(distances), choice, TRUE, TRUE, 0);
    }
    app->button_choice[0] = app->button_choice[1] = 0;
    if (app->page_buttons_watch) {
        GtkWidget *page_buttons = choice_row(app, "Physical page buttons");
        app->button_choice[0] = setting_choice("Standard", G_CALLBACK(choose_page_buttons), app, 0, !app->reverse_page_buttons);
        app->button_choice[1] = setting_choice("Reversed", G_CALLBACK(choose_page_buttons), app, 1, app->reverse_page_buttons);
        gtk_box_pack_start(GTK_BOX(page_buttons), app->button_choice[0], TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(page_buttons), app->button_choice[1], TRUE, TRUE, 0);
    }
    GtkWidget *checks = choice_row(app, "Check for new stories when opening");
    app->check_choice[0] = setting_choice("On", G_CALLBACK(choose_check_on_open), app, 1, app->check_on_open);
    app->check_choice[1] = setting_choice("Off", G_CALLBACK(choose_check_on_open), app, 0, !app->check_on_open);
    gtk_box_pack_start(GTK_BOX(checks), app->check_choice[0], TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(checks), app->check_choice[1], TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(list), gtk_hseparator_new(), FALSE, TRUE, 0);

    render_updates(app);
    gtk_box_pack_start(GTK_BOX(list), gtk_hseparator_new(), FALSE, TRUE, 0);

    section(app, "Hacker News account");
    render_account(app);
    render_credit(app);
    app->content = scroll;
    gtk_widget_show_all(app->content);
    pagination(app, 1, 1, FALSE);
}

static void render(App *app, int anchor) {
    header(app);
    switch (app->screen) {
    case FEED:
        render_list(app, local_command(app, "view", feed_keys[app->feed], app->page, app->feed_size, anchor), FALSE);
        break;
    case COMMENTS:
        if (app->content) gtk_widget_destroy(app->content);
        app->content = 0;
        clear_content(app, FALSE);
        gtk_widget_show_all(app->content);
        pagination(app, 1, 1, FALSE);
        start_discussion_read(app);
        break;
    case ARTICLE:
        render_article(app);
        break;
    case OPTIONS:
        render_options(app);
        break;
    }
    raise_bar(app);
}

static void start_prefetch(App *app);

static void prefetch_finished(GPid pid, gint status, gpointer data) {
    App *app = data;
    (void)status;
    g_spawn_close_pid(pid);
    app->prefetching = FALSE;
    if (app->prefetch_due) start_prefetch(app);
}

/* Download the comments and articles of this page and the next, so opening them is instant. */
static void start_prefetch(App *app) {
    app->prefetch_due = app->prefetching;
    if (app->prefetching || app->feed == 6) return;
    char *page = g_strdup_printf("%d", app->page);
    char *size = g_strdup_printf("%d", app->feed_size);
    char *argv[] = {(char *)app->backend, (char *)app->cache, "prefetch", (char *)feed_keys[app->feed], page, size, 0};
    GPid pid;
    app->prefetching = g_spawn_async(0, argv, 0, G_SPAWN_DO_NOT_REAP_CHILD |
        G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, 0, 0, &pid, 0);
    g_free(page);
    g_free(size);
    if (app->prefetching) g_child_watch_add(pid, prefetch_finished, app);
}

static void finished(GPid pid, gint status, gpointer data) {
    App *app = data;
    Task task = app->pending;
    g_spawn_close_pid(pid);
    app->active = FALSE;
    gboolean current = task.revision == app->revision;
    gboolean same_feed = task.operation == SYNC && app->screen == FEED && task.feed == app->feed;
    if (current || same_feed) {
        if (status != 0) {
            if (task.operation == LOAD_ARTICLE) say(app, "Couldn’t extract the article text.");
            else if (task.operation == LOAD_ABOUT) say(app, "Couldn’t load the project page.");
            else say(app, task.fresh ? "Couldn’t reach Hacker News. Showing cached stories." : "Offline · cached stories");
        } else {
            say(app, "");
        }
        if (status == 0 || task.operation == HYDRATE) render(app, current ? task.anchor : app->first_id);
    }
    if (status == 0 && task.feed == app->feed) start_prefetch(app);
    if (app->queued && !app->active) {
        app->queued = FALSE;
        Task queued = *(Task *)g_object_get_data(G_OBJECT(app->window), "hn-next-task");
        if (queued.revision == app->revision) request(app, queued);
    }
}

static void reader_finished(GPid pid, gint status, gpointer data) {
    ReaderJob *job = data;
    App *app = job->app;
    Task task = job->task;
    g_free(job);
    g_spawn_close_pid(pid);
    if (app->reading_revision == task.revision) app->reading_active = FALSE;
    if (task.revision != app->revision) return;
    app->reading_pending = FALSE;
    if (status != 0) {
        say(app, task.operation == LOAD_ABOUT ? "Couldn’t load the project page." : "Couldn’t extract the article text.");
        if (app->screen == ARTICLE) render(app, 0);
        return;
    }
    say(app, "");
    render(app, task.anchor);
}

static void request_reader(App *app, Task task) {
    if (app->reading_active && app->reading_revision == task.revision) return;
    if (task.operation == LOAD_LINK && !app->link_url) return;
    const char *operations[] = {"sync", "hydrate", "article", "about", "link"};
    char *id = g_strdup_printf("%d", task.id);
    char *page = g_strdup_printf("%d", task.page);
    char *size = g_strdup_printf("%d", task.size);
    char *anchor = g_strdup_printf("%d", task.anchor);
    char *argv[] = {(char *)app->backend, (char *)app->cache, (char *)operations[task.operation],
                    task.operation == LOAD_LINK ? app->link_url : id, page, size, anchor, 0};
    GPid pid;
    gboolean started = g_spawn_async(0, argv, 0, G_SPAWN_DO_NOT_REAP_CHILD |
        G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, 0, 0, &pid, 0);
    g_free(id);
    g_free(page);
    g_free(size);
    g_free(anchor);
    if (!started) {
        say(app, "Couldn’t start the data service.");
        return;
    }
    ReaderJob *job = g_malloc(sizeof(*job));
    job->app = app;
    job->task = task;
    app->reading_active = TRUE;
    app->reading_revision = task.revision;
    g_child_watch_add(pid, reader_finished, job);
}

static void request(App *app, Task task) {
    if (task.operation >= LOAD_ARTICLE) {
        request_reader(app, task);
        return;
    }
    if (app->active) {
        Task *copy = g_malloc(sizeof(task));
        *copy = task;
        g_object_set_data_full(G_OBJECT(app->window), "hn-next-task", copy, g_free);
        app->queued = TRUE;
        return;
    }
    const char *operations[] = {"sync", "hydrate", "article", "about"};
    char *id = g_strdup_printf("%d", task.id);
    char *page = g_strdup_printf("%d", task.page);
    char *size = g_strdup_printf("%d", task.size);
    char *anchor = g_strdup_printf("%d", task.anchor);
    const char *target = task.operation <= HYDRATE ? feed_keys[task.feed] : id;
    char *argv[] = {(char *)app->backend, (char *)app->cache, (char *)operations[task.operation],
                    (char *)target, page, size,
                    anchor, 0};
    GPid pid;
    gboolean started = g_spawn_async(0, argv, 0, G_SPAWN_DO_NOT_REAP_CHILD |
        G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, 0, 0, &pid, 0);
    g_free(id);
    g_free(page);
    g_free(size);
    g_free(anchor);
    if (!started) {
        say(app, "Couldn’t start the data service.");
        return;
    }
    app->active = TRUE;
    app->pending = task;
    g_child_watch_add(pid, finished, app);
}

static void refresh_feed(App *app, gboolean manual) {
    if (app->feed == 6) {
        render(app, 0);
        return;
    }
    if (app->active && app->pending.operation == SYNC && app->pending.revision == app->revision) return;
    if (manual) say(app, "Refreshing…");
    int anchor = app->page > 1 ? app->first_id : 0;
    request(app, (Task){SYNC, app->revision, app->feed, 0, app->page, app->feed_size, anchor, manual});
}

static void refresh_clicked(GtkWidget *widget, App *app) {
    (void)widget;
    close_bar(app);
    if (app->screen == FEED) refresh_feed(app, TRUE);
}

static gboolean load_story(App *app, int id) {
    char *story_id = g_strdup_printf("%d", id);
    char *detail = local_command(app, "detail", story_id, 0, 0, 0);
    char **parts = detail ? g_strsplit(detail, "\t", 8) : 0;
    if (!parts || g_strv_length(parts) != 8) {
        if (parts) g_strfreev(parts);
        g_free(detail);
        g_free(story_id);
        return FALSE;
    }
    g_free(app->discussion_text);
    g_free(app->discussion_title);
    app->discussion_title = decode(parts[2]);
    g_free(app->article_url);
    app->discussion_text = decode(parts[4]);
    app->article_url = decode(parts[5]);
    char *saved = decode(g_strchomp(parts[7]));
    app->discussion_saved = g_str_equal(saved, "true");
    g_free(saved);
    g_strfreev(parts);
    g_free(detail);
    g_free(story_id);
    app->story = id;
    return TRUE;
}

static void open_replies(GtkWidget *widget, App *app) {
    int id = value_of(widget);
    if (app->screen == COMMENTS) {
        if (app->depth >= 31) return;
        remember_comment_position(app);
        ++app->depth;
    } else {
        if (!load_story(app, id)) {
            say(app, "Story unavailable. Refresh this page to try again.");
            return;
        }
        app->depth = 0;
    }
    app->comment_id[app->depth] = id;
    app->comment_anchor[app->depth] = 0;
    app->comment_offset[app->depth] = 0;
    select_screen(app, COMMENTS);
}

static void navigate(App *app, int delta) {
    close_bar(app);
    if (app->screen == FEED) {
        int page = app->page + delta;
        if (page < 1 || page > app->pages) return;
        app->page = page;
        app->revision++;
        say(app, "");
        render(app, 0);
        save_position(app);
        hydrate_feed_page(app);
        return;
    }
    GtkAdjustment *scroll = app->screen == COMMENTS ? app->comment_scroll :
        app->screen == ARTICLE ? app->reading_position : 0;
    if (!scroll) return;
    double page = gtk_adjustment_get_page_size(scroll);
    /* A full page keeps one line of overlap so the reader doesn't lose their place. */
    double step = app->scroll_divisor == 1 ? page - reader_line(app, app->screen) : page / app->scroll_divisor;
    if (step < page / 4) step = page / 4;
    double target = gtk_adjustment_get_value(scroll) + delta * step;
    double last = gtk_adjustment_get_upper(scroll) - page;
    if (target > last) target = last;
    if (target < 0) target = 0;
    gtk_adjustment_set_value(scroll, target);
    if (app->screen == COMMENTS) {
        remember_comment_position(app);
        save_position(app);
    }
}

static void turn_page(GtkWidget *widget, App *app) {
    navigate(app, value_of(widget));
}

#ifdef __linux__
#include "page-buttons.h"
#endif

static void go_back(GtkWidget *widget, App *app) {
    (void)widget;
    if (app->screen == FEED) {
        app->exit_status = RETURN_TO_KINDLE_HOME;
        app->no_resume = TRUE;
        forget_position(app);
        gtk_widget_destroy(app->window);
    } else if (app->screen == COMMENTS && app->depth > 0) {
        app->depth--;
        select_screen(app, COMMENTS);
    } else if (app->screen == ARTICLE && app->reading_about) {
        app->reading_about = FALSE;
        select_screen(app, OPTIONS);
        g_idle_add(settings_to_end, app);
    } else if (app->screen == ARTICLE) {
        select_screen(app, COMMENTS);
    } else if (app->screen == OPTIONS) {
        app->feed_size = fit_feed(app);
        select_screen(app, FEED);
        hydrate_feed_page(app);
    } else {
        select_screen(app, FEED);
    }
}

static void show_options(GtkWidget *widget, App *app) {
    (void)widget;
    if (app->screen == FEED) select_screen(app, OPTIONS);
    else select_screen(app, FEED);
}

static void quit_app(GtkWidget *widget, App *app) {
    (void)widget;
    if (app->screen == COMMENTS) remember_comment_position(app);
    save_position(app);
    gtk_main_quit();
}

static gboolean position_value(const char *token, long long low, long long high, int *value) {
    char *end;
    long long parsed = g_ascii_strtoll(token, &end, 10);
    *value = (int)parsed;
    return end != token && !*end && parsed >= low && parsed <= high;
}

/* Returns TRUE when a discussion was restored and its screen is already showing. */
static gboolean restore_position(App *app) {
    char *path = g_build_filename(app->cache, "position", (void *)0);
    char *text = 0;
    gboolean loaded = g_file_get_contents(path, &text, 0, 0);
    g_free(path);
    if (!loaded) return FALSE;
    char **t = g_strsplit(text, " ", -1);
    g_free(text);
    guint count = g_strv_length(t);
    int version = 0, feed = 0, page = 0, first = 0, open = 0, story = 0, depth = 0, reading = 0, scroll = 0;
    int ids[32] = {0}, anchors[32] = {0}, offsets[32] = {0};
    const long long max = 2147483647;
    gboolean ok = count >= 5 && count <= 105 &&
        position_value(t[0], 1, 1, &version) && position_value(t[1], 0, 6, &feed) &&
        position_value(t[2], 1, 100000, &page) && position_value(t[3], 0, max, &first) &&
        position_value(t[4], 0, 1, &open);
    if (ok && open) {
        ok = count >= 8 && position_value(t[5], 1, max, &story) && position_value(t[6], 0, 31, &depth) &&
            (count == 7 + 3 * (guint)(depth + 1) || count == 9 + 3 * (guint)(depth + 1));
        for (int i = 0; ok && i <= depth; ++i)
            ok = position_value(t[7 + 3 * i], 1, max, &ids[i]) &&
                position_value(t[8 + 3 * i], -1, max, &anchors[i]) &&
                position_value(t[9 + 3 * i], -max, max, &offsets[i]);
        ok = ok && ids[0] == story;
        if (ok && count == 9 + 3 * (guint)(depth + 1))
            ok = position_value(t[7 + 3 * (depth + 1)], 0, 1, &reading) &&
                position_value(t[8 + 3 * (depth + 1)], 0, max, &scroll);
    } else if (ok) {
        ok = count == 5;
    }
    g_strfreev(t);
    if (!ok) return FALSE;
    app->feed = feed;
    app->page = page;
    app->first_id = first;
    if (!open || !load_story(app, story)) return FALSE;
    app->depth = depth;
    for (int i = 0; i <= depth; ++i) {
        app->comment_id[i] = ids[i];
        app->comment_anchor[i] = anchors[i];
        app->comment_offset[i] = offsets[i];
    }
    /* The open-time check waits for the feed, so it can't repaint the restored discussion. */
    app->refresh_due = app->check_on_open;
    if (reading) {
        app->reading_about = FALSE;
        set_link(app, 0);
        app->restore_offset = scroll;
        open_reader(app);
    } else {
        select_screen(app, COMMENTS);
    }
    return TRUE;
}

/* Keep the position current while reading, so any exit (browser, power, a killed app) resumes
   at the same article, scroll and comment thread. */
static gboolean autosave_position(gpointer data) {
    App *app = data;
    if (app->screen == COMMENTS) remember_comment_position(app);
    /* Until the article is on screen and scrolled back, its offset would overwrite the saved one. */
    if (app->screen == ARTICLE && (!app->reading_position || app->restore_offset > 0)) return TRUE;
    if (app->screen == COMMENTS || app->screen == ARTICLE) save_position(app);
    return TRUE;
}

/* The page and the bar share one GtkLayout, which gives its children no size of its own. */
static gboolean fit_root(gpointer data) {
    App *app = data;
    app->root_idle = 0;
    GtkAllocation area;
    gtk_widget_get_allocation(app->root, &area);
    if (area.width < 2 || (area.width == app->root_width && area.height == app->root_height)) return FALSE;
    gboolean turned = app->root_width && area.width != app->root_width;
    app->root_width = area.width;
    app->root_height = area.height;
    gtk_layout_set_size(GTK_LAYOUT(app->root), area.width, area.height);
    gtk_widget_set_size_request(app->stack, area.width, area.height);
    gtk_widget_set_size_request(app->bar, area.width, -1);
    /* Settings wraps its text to the page width. */
    if (turned && app->screen == OPTIONS) select_screen(app, OPTIONS);
    return FALSE;
}

static void root_allocated(GtkWidget *widget, GtkAllocation *area, App *app) {
    (void)widget;
    if ((area->width != app->root_width || area->height != app->root_height) && !app->root_idle)
        app->root_idle = g_idle_add(fit_root, app);
}

static gboolean start(gpointer data) {
    App *app = data;
    app->ready = TRUE;
    app->feed_size = fit_feed(app);
    if (restore_position(app)) return FALSE;
    render(app, app->first_id);
    if (app->check_on_open) refresh_feed(app, FALSE);
    return FALSE;
}

int main(int argc, char **argv) {
    if (argc != 3) {
        g_printerr("Usage: hnink-ui PATH-TO-DATA-BINARY CACHE-DIR\n");
        return 2;
    }
    App app = {0};
    app.backend = argv[1];
    app.cache = argv[2];
    app.scroll_divisor = 1;
    app.page = 1;
    if (!gtk_init_check(&argc, &argv)) {
        g_printerr("HNink could not connect to the display.\n");
        return 1;
    }
    g_mkdir_with_parents(app.cache, 0755);
    app.collapsed = g_hash_table_new(0, 0);
    load_typography(&app);
    load_account(&app);
    app.reverse_page_buttons = read_setting(&app, "reverse-page-buttons", 0) == 1;
    int divisor = read_setting(&app, "scroll-distance", app.scroll_divisor);
    if (divisor >= 1 && divisor <= SCROLL_DISTANCE_COUNT) app.scroll_divisor = divisor;
    app.check_on_open = read_setting(&app, "check-on-open", 1) != 0;

    gtk_rc_parse_string(
        "style \"hnink-paper\" { bg[NORMAL] = \"#ffffff\" } "
        "widget \"*hnink-paper\" style \"hnink-paper\" "
        "style \"hnink-scrollbar\" { "
        "GtkRange::slider-width = 14 GtkRange::trough-border = 2 GtkScrollbar::min-slider-length = 64 "
        "bg[NORMAL] = \"#303030\" bg[ACTIVE] = \"#dedede\" bg[PRELIGHT] = \"#202020\" } "
        "widget \"*hnink-discussion-scrollbar\" style \"hnink-scrollbar\"");
#if defined(GTK_MAJOR_VERSION) && GTK_MAJOR_VERSION >= 3
    GtkCssProvider *paper = gtk_css_provider_new();
    gtk_css_provider_load_from_data(paper,
        "#hnink-paper { background: #fff; color: #191919; }"
        "#hnink-discussion-scrollbar trough { background: #e0e0e0; min-width: 12px; }"
        "#hnink-discussion-scrollbar slider { background: #333; min-width: 12px; min-height: 56px; }",
        -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(paper),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(paper);
#endif
    app.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(app.window, "hnink-paper");
    gtk_widget_ensure_style(app.window);
    /* The official GitHub mark ships next to the binaries; without it the credit is text only. */
    char *app_dir = g_path_get_dirname(app.backend);
    char *mark_path = g_build_filename(app_dir, "github-mark.png", (void *)0);
    app.project_mark = cairo_image_surface_create_from_png(mark_path);
    if (cairo_surface_status(app.project_mark) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(app.project_mark);
        app.project_mark = 0;
    }
    g_free(mark_path);
    g_free(app_dir);
    app.ui_font = pango_font_description_copy(
        pango_context_get_font_description(gtk_widget_get_pango_context(app.window)));
    find_font_families(&app);
    int line_height = 0;
    measure_text(&app, app.ui_font, "HgjÅ", 0, &line_height);
    app.icon_size = line_height > 28 ? line_height : 28;
    app.tap_size = app.icon_size + app.icon_size / 2;
    if (app.tap_size < 52) app.tap_size = 52;
#ifdef __linux__
    int width = gdk_screen_get_width(gdk_screen_get_default());
    int height = gdk_screen_get_height(gdk_screen_get_default());
    int short_edge = width < height ? width : height;
    if (app.icon_size < short_edge / 24) app.icon_size = short_edge / 24;
    if (app.tap_size < short_edge / 15) app.tap_size = short_edge / 15;
#endif
#ifdef __linux__
    gtk_window_maximize(GTK_WINDOW(app.window));
#else
    gtk_window_set_title(GTK_WINDOW(app.window), "HNink");
    gtk_window_set_default_size(GTK_WINDOW(app.window), 650, 850);
#endif
    g_signal_connect(app.window, "destroy", G_CALLBACK(quit_app), &app);

    app.root = gtk_layout_new(0, 0);
    gtk_widget_set_name(app.root, "hnink-paper");
    gtk_container_add(GTK_CONTAINER(app.window), app.root);
    g_signal_connect(app.root, "size-allocate", G_CALLBACK(root_allocated), &app);
    GtkWidget *stack = gtk_vbox_new(FALSE, 6);
    app.stack = stack;
    gtk_container_set_border_width(GTK_CONTAINER(stack), PAGE_MARGIN);
    gtk_layout_put(GTK_LAYOUT(app.root), stack, 0, 0);

    /* One small line at the top of every page. */
    app.strip = button("", G_CALLBACK(strip_tapped), &app, 0);
    action_name(app.strip, "Show menu");
    gtk_widget_destroy(gtk_bin_get_child(GTK_BIN(app.strip)));
    at_least(app.strip, 0, app.tap_size * 2 / 3);
    GtkWidget *strip_row = gtk_hbox_new(FALSE, 8);
    app.strip_text = label("", 0);
    PangoFontDescription *small = scaled_font(app.ui_font, 83);
    gtk_widget_modify_font(app.strip_text, small);
    pango_font_description_free(small);
    gtk_label_set_ellipsize(GTK_LABEL(app.strip_text), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(strip_row), app.strip_text, FALSE, TRUE, 4);
    gtk_box_pack_start(GTK_BOX(strip_row), icon_widget(ICON_DOWN, app.icon_size / 2), FALSE, FALSE, 4);
    gtk_container_add(GTK_CONTAINER(app.strip), strip_row);
    gtk_box_pack_start(GTK_BOX(stack), app.strip, FALSE, TRUE, 0);
    app.bar_space = gtk_vbox_new(FALSE, 0);
    gtk_box_pack_start(GTK_BOX(stack), app.bar_space, FALSE, TRUE, 0);

    /* The bar has its own window, so it can lie over the page without moving it. */
    app.bar = gtk_event_box_new();
    gtk_widget_set_name(app.bar, "hnink-paper");
    gtk_layout_put(GTK_LAYOUT(app.root), app.bar, 0, 0);
    GtkWidget *bar_frame = gtk_vbox_new(FALSE, 0);
    gtk_container_add(GTK_CONTAINER(app.bar), bar_frame);
    GtkWidget *bar_rows = gtk_vbox_new(FALSE, 8);
    gtk_container_set_border_width(GTK_CONTAINER(bar_rows), PAGE_MARGIN);
    gtk_box_pack_start(GTK_BOX(bar_frame), bar_rows, FALSE, TRUE, 0);
    for (int line = 0; line < 2; ++line)
        gtk_box_pack_start(GTK_BOX(bar_frame), gtk_hseparator_new(), FALSE, TRUE, 0);

    app.header = gtk_hbox_new(FALSE, 12);
    app.left = action(ICON_ARROW_LEFT, "Back to Kindle Home", G_CALLBACK(go_back), &app, 0);
    app.heading = label("HNink", "<span size='x-large' weight='bold'>%s</span>");
    gtk_label_set_ellipsize(GTK_LABEL(app.heading), PANGO_ELLIPSIZE_END);
    GtkWidget *fold = button("", G_CALLBACK(fold_bar), &app, 0);
    action_name(fold, "Hide menu");
    gtk_widget_destroy(gtk_bin_get_child(GTK_BIN(fold)));
    GtkWidget *fold_row = gtk_hbox_new(FALSE, 8);
    app.bar_fold = icon_widget(ICON_UP, app.icon_size / 2);
    gtk_box_pack_start(GTK_BOX(fold_row), app.heading, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(fold_row), app.bar_fold, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(fold), fold_row);
    app.refresh = action(ICON_REFRESH, "Refresh", G_CALLBACK(refresh_clicked), &app, 0);
    gtk_box_pack_start(GTK_BOX(app.header), app.left, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(app.header), fold, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(app.header), app.refresh, FALSE, FALSE, 0);
    app.discussion_save = action(ICON_SAVE, "Save story", G_CALLBACK(bookmark), &app, 0);
    app.discussion_globe = action(ICON_GLOBE, "Open article in browser", G_CALLBACK(open_publisher), &app, 0);
    app.options = action(ICON_GEAR, "Settings", G_CALLBACK(show_options), &app, 0);
    gtk_box_pack_end(GTK_BOX(app.header), app.options, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar_rows), app.header, FALSE, TRUE, 0);
    int page_width = 650;
#ifdef __linux__
    page_width = short_edge;
#endif
    app.feed_tabs = make_feed_tabs(&app, page_width - 2 * PAGE_MARGIN);
    gtk_box_pack_start(GTK_BOX(bar_rows), app.feed_tabs, FALSE, TRUE, 0);
    app.status = label("", 0);
    gtk_label_set_ellipsize(GTK_LABEL(app.status), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(bar_rows), app.status, FALSE, TRUE, 0);

    app.body = gtk_vbox_new(FALSE, 0);
    g_signal_connect(app.body, "size-allocate", G_CALLBACK(feed_body_allocated), &app);
    gtk_box_pack_start(GTK_BOX(stack), app.body, TRUE, TRUE, 0);
    app.footer = gtk_hbox_new(FALSE, 10);
    app.previous = action(ICON_BACK, "Previous page", G_CALLBACK(turn_page), &app, -1);
    app.next = action(ICON_NEXT, "Next page", G_CALLBACK(turn_page), &app, 1);
    app.page_label = gtk_label_new("");
    app.back = action(ICON_ARROW_LEFT, "Back", G_CALLBACK(go_back), &app, 0);
    app.discussion_book = action(ICON_BOOK, "Read article", G_CALLBACK(load_article), &app, 0);
    app.scroll_up = action(ICON_UP, "Scroll up", G_CALLBACK(turn_page), &app, -1);
    GtkAccelGroup *keys = gtk_accel_group_new();
    gtk_window_add_accel_group(GTK_WINDOW(app.window), keys);
    gtk_widget_add_accelerator(app.left, "clicked", keys, 0xff1b, 0, 0);
    gtk_widget_add_accelerator(app.back, "clicked", keys, 0xff1b, 0, 0);
#ifdef __linux__
    app.page_buttons_watch = watch_page_buttons(&app);
    gtk_window_set_title(GTK_WINDOW(app.window), app.page_buttons_watch
        ? "L:A_N:application_ID:org.hnink.kindle_PC:T_O:UD"
        : "L:A_N:application_ID:org.hnink.kindle_PC:T");
#endif
    if (!app.page_buttons_watch) {
        gtk_widget_add_accelerator(app.previous, "clicked", keys, 0xff55, 0, 0);
        gtk_widget_add_accelerator(app.scroll_up, "clicked", keys, 0xff55, 0, 0);
        gtk_widget_add_accelerator(app.next, "clicked", keys, 0xff56, 0, 0);
    }
    gtk_widget_add_accelerator(app.refresh, "clicked", keys, 0xffc2, 0, 0);
    g_object_unref(keys);
    gtk_box_pack_start(GTK_BOX(app.footer), app.back, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(app.footer), app.discussion_book, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(app.footer), app.discussion_save, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(app.footer), app.discussion_globe, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(app.footer), app.previous, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(app.footer), app.page_label, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(app.footer), app.next, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(app.footer), app.scroll_up, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(stack), app.footer, FALSE, TRUE, 0);
    /* Docked below Settings instead of inside it, so it never covers the fields. */
    app.keyboard = gtk_vbox_new(FALSE, 0);
    gtk_widget_set_no_show_all(app.keyboard, TRUE);
    gtk_box_pack_end(GTK_BOX(stack), app.keyboard, FALSE, TRUE, 0);
    gtk_widget_show_all(app.window);
    say(&app, "");
    header(&app);
    g_idle_add(start, &app);
    g_timeout_add_seconds(2, autosave_position, &app);
    gtk_main();
    if (app.account_watch) g_source_remove(app.account_watch);
    g_free(app.username);
    if (app.page_buttons_watch) g_source_remove(app.page_buttons_watch);
#ifdef __linux__
    if (app.button_orientation_watch) g_source_remove(app.button_orientation_watch);
    if (app.button_steps) g_string_free(app.button_steps, TRUE);
#endif
    if (app.feed_layout_idle) g_source_remove(app.feed_layout_idle);
    if (app.root_idle) g_source_remove(app.root_idle);
    pango_font_description_free(app.ui_font);
    if (app.project_mark) cairo_surface_destroy(app.project_mark);
    stop_discussion_read(&app);
    clear_comment_window(&app);
    g_hash_table_destroy(app.collapsed);
    g_free(app.browser_url);
    g_free(app.link_url);
    g_free(app.discussion_pending);
    g_free(app.update_text);
    g_free(app.last_output);
    g_free(app.notice);
    g_free(app.progress);
    g_free(app.reading_text);
    g_free(app.article_url);
    g_free(app.discussion_text);
    g_free(app.discussion_title);
    g_free(app.updated);
    return app.exit_status;
}
