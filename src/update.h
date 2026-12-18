/* Settings › Updates. The data service asks GitHub for the newest release, downloads it and
   swaps the app folder; the UI only shows where that stands, then restarts into the new one.
   Betas count only while "Include beta versions" is on. */
enum { RESTART_AFTER_UPDATE = 11 };
typedef enum {
    UPDATE_IDLE, UPDATE_CHECKING, UPDATE_CURRENT, UPDATE_FOUND, UPDATE_KPM,
    UPDATE_INSTALLING, UPDATE_FAILED, UPDATE_DONE,
} UpdateState;

static struct {
    UpdateState state;
    guint watch;
    int percent;
    char *version, *size, *error;
    GtkWidget *status, *action, *beta_choice[2];
} updater;

static gboolean update_betas(App *app) {
    return read_setting(app, "update-betas", 0) == 1;
}

static void show_update(App *app) {
    if (app->screen != OPTIONS || !updater.status) return;
    char *text = 0, *button_text = 0;
    switch (updater.state) {
    case UPDATE_IDLE:
        text = g_strdup("");
        break;
    case UPDATE_CHECKING:
        text = g_strdup("Checking GitHub…");
        break;
    case UPDATE_CURRENT:
        text = g_strdup("No updates. You have the latest version.");
        break;
    case UPDATE_FOUND:
        text = g_strdup_printf("Version %s is available (%s).", updater.version, updater.size);
        button_text = g_strdup_printf("Install %s", updater.version);
        break;
    case UPDATE_KPM:
        text = g_strdup_printf("Version %s is available. HNink was installed with KPM, so update it there.",
            updater.version);
        break;
    case UPDATE_INSTALLING:
        text = updater.percent < 100 ? g_strdup_printf("Downloading… %d%%", updater.percent) : g_strdup("Installing…");
        break;
    case UPDATE_FAILED:
        text = g_strdup(updater.error ? updater.error : "Couldn’t check for updates.");
        break;
    case UPDATE_DONE:
        text = g_strdup_printf("Installed %s. Restarting…", updater.version);
        break;
    }
    gtk_label_set_text(GTK_LABEL(updater.status), text);
    gtk_button_set_label(GTK_BUTTON(updater.action), button_text ? button_text : "Check for updates");
    gboolean busy = updater.state == UPDATE_CHECKING || updater.state == UPDATE_INSTALLING ||
        updater.state == UPDATE_DONE;
    gtk_widget_set_sensitive(updater.action, !busy);
    for (int i = 0; i < 2; ++i) gtk_widget_set_sensitive(updater.beta_choice[i], !busy);
    g_free(text);
    g_free(button_text);
}

static gboolean restart_after_update(gpointer data) {
    App *app = data;
    save_position(app);
    app->exit_status = RESTART_AFTER_UPDATE;
    gtk_main_quit();
    return FALSE;
}

static void set_update_text(char **slot, const char *field) {
    g_free(*slot);
    *slot = decode(field);
}

static void read_update_record(App *app, char *line) {
    char **parts = g_strsplit(g_strchomp(line), "\t", -1);
    const char *kind = parts[0] ? parts[0] : "";
    int fields = (int)g_strv_length(parts) - 1;
    if (g_str_equal(kind, "current")) {
        updater.state = UPDATE_CURRENT;
    } else if (g_str_equal(kind, "update") && fields >= 2) {
        set_update_text(&updater.version, parts[1]);
        set_update_text(&updater.size, parts[2]);
        updater.state = UPDATE_FOUND;
    } else if (g_str_equal(kind, "kpm") && fields >= 1) {
        set_update_text(&updater.version, parts[1]);
        updater.state = UPDATE_KPM;
    } else if (g_str_equal(kind, "progress") && fields >= 1) {
        char *percent = decode(parts[1]);
        updater.percent = number(percent);
        g_free(percent);
        updater.state = UPDATE_INSTALLING;
    } else if (g_str_equal(kind, "installed") && fields >= 1) {
        set_update_text(&updater.version, parts[1]);
        updater.state = UPDATE_DONE;
        g_timeout_add(1500, restart_after_update, app);
    } else if (g_str_equal(kind, "error") && fields >= 1) {
        set_update_text(&updater.error, parts[1]);
        updater.state = UPDATE_FAILED;
    }
    g_strfreev(parts);
}

static gboolean read_update_reply(GIOChannel *channel, GIOCondition condition, gpointer data) {
    App *app = data;
    for (;;) {
        char *line = 0;
        GIOStatus status = g_io_channel_read_line(channel, &line, 0, 0, 0);
        if (status == G_IO_STATUS_NORMAL && line) {
            read_update_record(app, line);
            g_free(line);
            continue;
        }
        g_free(line);
        if (status == G_IO_STATUS_AGAIN && !(condition & (G_IO_HUP | G_IO_ERR))) {
            show_update(app);
            return TRUE;
        }
        break;
    }
    /* The service has finished. Anything still in progress means it stopped without an answer. */
    updater.watch = 0;
    if (updater.state == UPDATE_CHECKING || updater.state == UPDATE_INSTALLING) {
        g_free(updater.error);
        updater.error = g_strdup(updater.state == UPDATE_CHECKING ? "Couldn’t check for updates." :
            "The update stopped. The current version is unchanged.");
        updater.state = UPDATE_FAILED;
    }
    show_update(app);
    return FALSE;
}

static void start_update(App *app, const char *operation) {
    if (updater.watch) return;
    char *argv[] = {(char *)app->backend, (char *)app->cache, (char *)operation,
        update_betas(app) ? "1" : "0", 0};
    GPid pid;
    gint output;
    if (!g_spawn_async_with_pipes(0, argv, 0, G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDERR_TO_DEV_NULL,
        0, 0, &pid, 0, &output, 0, 0)) {
        g_free(updater.error);
        updater.error = g_strdup("Couldn’t start the update check.");
        updater.state = UPDATE_FAILED;
        show_update(app);
        return;
    }
    g_child_watch_add(pid, reap_child, 0);
    GIOChannel *pipe = g_io_channel_unix_new(output);
    g_io_channel_set_close_on_unref(pipe, TRUE);
    g_io_channel_set_flags(pipe, G_IO_FLAG_NONBLOCK, 0);
    updater.watch = g_io_add_watch_full(pipe, G_PRIORITY_DEFAULT_IDLE,
        G_IO_IN | G_IO_HUP | G_IO_ERR, read_update_reply, app, 0);
    g_io_channel_unref(pipe);
    updater.percent = 0;
    updater.state = g_str_equal(operation, "update-install") ? UPDATE_INSTALLING : UPDATE_CHECKING;
    show_update(app);
}

static void update_clicked(GtkWidget *widget, App *app) {
    (void)widget;
    start_update(app, updater.state == UPDATE_FOUND ? "update-install" : "update-check");
}

/* Turning betas off after a beta was found checks again, so the beta offer goes away. */
static void choose_update_betas(GtkWidget *widget, App *app) {
    gboolean betas = value_of(widget) != 0;
    if (updater.watch || betas == update_betas(app) || !save_setting(app, "update-betas", betas)) return;
    select_choice(updater.beta_choice, 2, widget);
    if (updater.state != UPDATE_IDLE) start_update(app, "update-check");
}

static void render_updates(App *app) {
    section(app, "Updates");
    message(app, "Installed version  " HNINK_VERSION);
    GtkWidget *betas = choice_row(app, "Include beta versions");
    gboolean on = update_betas(app);
    updater.beta_choice[0] = setting_choice("On", G_CALLBACK(choose_update_betas), app, 1, on);
    updater.beta_choice[1] = setting_choice("Off", G_CALLBACK(choose_update_betas), app, 0, !on);
    gtk_box_pack_start(GTK_BOX(betas), updater.beta_choice[0], TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(betas), updater.beta_choice[1], TRUE, TRUE, 0);
    updater.action = button("Check for updates", G_CALLBACK(update_clicked), app, 0);
    g_object_set_data(G_OBJECT(updater.action), "hn-outline", GINT_TO_POINTER(1));
    gtk_box_pack_start(GTK_BOX(app->content), updater.action, FALSE, TRUE, 8);
    updater.status = label("", 0);
    wrap(app, updater.status);
    gtk_box_pack_start(GTK_BOX(app->content), updater.status, FALSE, TRUE, 4);
    show_update(app);
}
