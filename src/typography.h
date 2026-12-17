static void load_typography(App *app) {
    /* Comments start one step larger: they are long reads in a narrower, indented column. */
    app->typography = (Typography){0, 0, {SYSTEM_SIZE, SYSTEM_SIZE + 2, SYSTEM_SIZE}};
    char *path = g_build_filename(app->cache, "typography", (void *)0);
    char *setting = 0;
    if (g_file_get_contents(path, &setting, 0, 0)) {
        char **parts = g_strsplit(g_strchomp(setting), " ", 0);
        if (g_strv_length(parts) == 5) {
            int family = number(parts[0]);
            int bold = number(parts[1]);
            if (family >= 0 && family < FONT_COUNT) app->typography.family = family;
            if (bold >= 0 && bold < BOLD_LEVELS) app->typography.bold = bold;
            for (int area = FEED; area <= ARTICLE; ++area) {
                int level = number(parts[area + 2]);
                if (level >= 0 && level < TEXT_SIZE_COUNT) app->typography.size[area] = level;
            }
        }
        g_strfreev(parts);
    }
    g_free(setting);
    g_free(path);
}

static void find_font_families(App *app) {
    app->font_families = 15u;
    PangoFontFamily **families = 0;
    int count = 0;
    pango_context_list_families(gtk_widget_get_pango_context(app->window), &families, &count);
    for (int family = 4; family < FONT_COUNT; ++family) {
        for (int i = 0; i < count; ++i) {
            if (g_ascii_strcasecmp(font_families[family], pango_font_family_get_name(families[i])) == 0) {
                app->font_families |= 1u << family;
                break;
            }
        }
    }
    g_free(families);
    if (!(app->font_families & (1u << app->typography.family))) app->typography.family = 0;
}

static gboolean save_typography(App *app, Typography next) {
    char *path = g_build_filename(app->cache, "typography", (void *)0);
    char *setting = g_strdup_printf("%d %d %d %d %d", next.family, next.bold,
        next.size[FEED], next.size[COMMENTS], next.size[ARTICLE]);
    gboolean saved = g_file_set_contents(path, setting, -1, 0);
    g_free(setting);
    g_free(path);
    say(app, saved ? "" : "Couldn’t save typography settings.");
    if (saved) {
        app->typography = next;
        app->feed_row_height = 0;
    }
    return saved;
}

enum { BOLD_CONTROL = 3 };

static void update_typography_controls(App *app) {
    for (int row = FEED; row <= BOLD_CONTROL; ++row) {
        int level = row == BOLD_CONTROL ? app->typography.bold : app->typography.size[row];
        int count = row == BOLD_CONTROL ? BOLD_LEVELS : TEXT_SIZE_COUNT;
        int first = row == BOLD_CONTROL ? 0 : 1;
        char *value = g_strdup_printf("%d / %d", level + first, count - 1 + first);
        gtk_label_set_text(GTK_LABEL(app->type_level[row]), value);
        g_free(value);
        gtk_widget_set_sensitive(app->type_down[row], level > 0);
        gtk_widget_set_sensitive(app->type_up[row], level < count - 1);
    }
}

static void update_typography_preview(App *app) {
    for (int area = FEED; area <= ARTICLE; ++area)
        reader_font(app, app->typography_preview[area], reader_scale(app, area), area == FEED);
}

static void adjust_typography(GtkWidget *widget, App *app) {
    int control = value_of(widget);
    int row = control / 2;
    int delta = control % 2 ? 1 : -1;
    Typography next = app->typography;
    if (row == BOLD_CONTROL) next.bold += delta;
    else next.size[row] += delta;
    if (!save_typography(app, next)) return;
    update_typography_preview(app);
    update_typography_controls(app);
}

static void stepper(App *app, int row, const char *title) {
    GtkWidget *line = gtk_hbox_new(FALSE, 8);
    GtkWidget *caption = label(title, 0);
    char *down_name = g_strdup_printf("Decrease %s", title);
    char *up_name = g_strdup_printf("Increase %s", title);
    GtkWidget *down = action(ICON_MINUS, down_name, G_CALLBACK(adjust_typography), app, row * 2);
    GtkWidget *up = action(ICON_PLUS, up_name, G_CALLBACK(adjust_typography), app, row * 2 + 1);
    g_free(down_name);
    g_free(up_name);
    GtkWidget *indicator = gtk_label_new("");
    app->type_level[row] = indicator;
    app->type_down[row] = down;
    app->type_up[row] = up;
    at_least(indicator, app->tap_size * 3 / 2, 0);
    gtk_box_pack_start(GTK_BOX(line), caption, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(line), down, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(line), indicator, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(line), up, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(app->content), line, FALSE, TRUE, 0);
}

static void choose_font_family(GtkWidget *widget, App *app) {
    Typography next = app->typography;
    next.family = value_of(widget);
    if (next.family == app->typography.family || !save_typography(app, next)) return;
    update_typography_preview(app);
    select_choice(app->font_choice, FONT_COUNT, widget);
}

/* Every font is on the page, each written in itself. */
static void render_fonts(App *app) {
    GtkWidget *row = 0;
    int shown = 0;
    for (int n = 0; n < FONT_COUNT; ++n) {
        app->font_choice[n] = 0;
        if (!(app->font_families & (1u << n))) continue;
        if (shown++ % 2 == 0) {
            row = gtk_hbox_new(TRUE, 8);
            gtk_box_pack_start(GTK_BOX(app->content), row, FALSE, TRUE, 0);
        }
        GtkWidget *choice = setting_choice(font_families[n], G_CALLBACK(choose_font_family), app, n,
            n == app->typography.family);
        PangoFontDescription *font = pango_font_description_copy(app->ui_font);
        if (n) pango_font_description_set_family(font, font_families[n]);
        gtk_widget_modify_font(gtk_bin_get_child(GTK_BIN(choice)), font);
        pango_font_description_free(font);
        app->font_choice[n] = choice;
        gtk_box_pack_start(GTK_BOX(row), choice, TRUE, TRUE, 0);
    }
    if (shown % 2) gtk_box_pack_start(GTK_BOX(row), gtk_label_new(""), TRUE, TRUE, 0);
}

static void render_typography(App *app) {
    static const char *samples[] = {"Feed: A story worth reading", "Comments: What do you think?",
        "Article: A quiet moment to read."};
    for (int area = FEED; area <= ARTICLE; ++area) {
        app->typography_preview[area] = label(samples[area], 0);
        wrap(app, app->typography_preview[area]);
        gtk_box_pack_start(GTK_BOX(app->content), app->typography_preview[area], FALSE, TRUE, 2);
    }
    update_typography_preview(app);
    gtk_box_pack_start(GTK_BOX(app->content), gtk_hseparator_new(), FALSE, TRUE, 0);

    message(app, "Font family");
    render_fonts(app);

    stepper(app, BOLD_CONTROL, "Boldness");
    for (int n = FEED; n <= ARTICLE; ++n)
        stepper(app, n, size_labels[n]);
    update_typography_controls(app);
}
