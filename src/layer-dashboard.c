#include "layer-dashboard.h"

#include "ha-agent-client.h"
#include "ha-dashboard-model.h"
#include "ha-i18n.h"

#include <gtk4-layer-shell.h>
#include <sys/stat.h>

struct _HaLayerDashboard {
  GtkWindow *window;
  GtkWidget *root_box;
  GtkWidget *hero_box;
  GtkImage *weather_icon;
  GtkLabel *weather_cond;
  GtkLabel *weather_temp;
  GtkLabel *weather_detail;
  GtkLabel *weather_hint;
  GtkImage *home_icon;
  GtkLabel *home_title;
  GtkLabel *home_temp;
  GtkLabel *home_detail;
  GtkWidget *home_dot;
  GtkFlowBox *grid;
  GtkWidget *nav_box;
  GtkWidget *btn_mute;
  GtkWidget *btn_night;
  GtkLabel *empty_label;
  GFileMonitor *monitor;
  GCancellable *cancellable;
  HaDashboardModel *model;
  char *path;
  char *page_id;
  char *nav_sig;
  gint64 file_mtime_sec;
  gint64 file_mtime_nsec;
  gint64 file_size;
  gboolean file_seen;
  gboolean available;
  HaDashboardOverlayAction on_open_controls;
  HaDashboardOverlayAction on_open_apps;
  HaDashboardSummaryCallback on_summary;
  gpointer user_data;
};

static GtkLabel *
make_label (const char *text, const char *css_class, PangoEllipsizeMode ellipsize, gboolean wrap)
{
  GtkWidget *label = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (label), 0.0f);
  gtk_label_set_wrap (GTK_LABEL (label), wrap);
  if (wrap)
    gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  if (ellipsize != PANGO_ELLIPSIZE_NONE)
    gtk_label_set_ellipsize (GTK_LABEL (label), ellipsize);
  gtk_widget_set_hexpand (label, TRUE);
  if (css_class != NULL)
    gtk_widget_add_css_class (label, css_class);
  return GTK_LABEL (label);
}

static char *
build_action_payload (const char *card_id, const char *action_id)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonNode) root = NULL;

  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "card");
  json_builder_add_string_value (builder, card_id);
  json_builder_set_member_name (builder, "action");
  json_builder_add_string_value (builder, action_id);
  json_builder_end_object (builder);
  root = json_builder_get_root (builder);
  return json_to_string (root, FALSE);
}

static void
on_agent_post_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (GError) error = NULL;
  GtkWidget *widget = GTK_WIDGET (source);
  (void) user_data;

  if (GTK_IS_WIDGET (widget))
    gtk_widget_remove_css_class (widget, "pending");

  if (!ha_agent_client_post_path_finish (source, result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    g_warning ("ha-shell dashboard action failed: %s", error->message);
  }
}

static void
dispatch_card_action (HaLayerDashboard *dash, GtkWidget *widget, const char *payload)
{
  if (payload == NULL || !dash->available)
    return;
  if (widget != NULL)
    gtk_widget_add_css_class (widget, "pending");
  ha_agent_client_post_json_async (G_OBJECT (widget != NULL ? widget : dash->root_box),
                                   "/dashboard/action",
                                   payload,
                                   dash->cancellable,
                                   on_agent_post_done,
                                   NULL);
}

static void
on_card_action_clicked (GtkButton *button, HaLayerDashboard *dash)
{
  const char *payload = g_object_get_data (G_OBJECT (button), "ha-action-payload");
  dispatch_card_action (dash, GTK_WIDGET (button), payload);
}

static void
on_card_primary_released (GtkGestureClick *gesture,
                          int              n_press,
                          double           x,
                          double           y,
                          gpointer         user_data)
{
  GtkWidget *tile = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));
  HaLayerDashboard *dash = user_data;
  const char *payload = g_object_get_data (G_OBJECT (tile), "ha-primary-payload");
  (void) n_press;

  if (x >= 0 && y >= 0 &&
      x <= gtk_widget_get_width (tile) &&
      y <= gtk_widget_get_height (tile)) {
    dispatch_card_action (dash, tile, payload);
  }
}

static void
on_system_action_clicked (GtkButton *button, HaLayerDashboard *dash)
{
  const char *action = g_object_get_data (G_OBJECT (button), "ha-system-action");
  g_autofree char *payload = NULL;

  if (action == NULL)
    return;

  if (g_strcmp0 (action, "refresh") == 0) {
    ha_layer_dashboard_refresh (dash);
  }
  payload = build_action_payload ("system", action);
  dispatch_card_action (dash, GTK_WIDGET (button), payload);
}

static void render_active_page (HaLayerDashboard *dash);

static void
on_page_tab_clicked (GtkButton *button, HaLayerDashboard *dash)
{
  const char *pid = g_object_get_data (G_OBJECT (button), "ha-page-id");
  if (pid == NULL)
    return;
  g_free (dash->page_id);
  dash->page_id = g_strdup (pid);
  render_active_page (dash);
}

static void
on_controls_clicked (GtkButton *button, HaLayerDashboard *dash)
{
  (void) button;
  if (dash->on_open_controls != NULL)
    dash->on_open_controls (dash->user_data);
}

static void
on_apps_clicked (GtkButton *button, HaLayerDashboard *dash)
{
  (void) button;
  if (dash->on_open_apps != NULL)
    dash->on_open_apps (dash->user_data);
}

static GtkWidget *
build_device_tile (HaLayerDashboard *dash, JsonObject *card)
{
  GtkWidget *tile = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *header = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *footer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *actions_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkImage *icon;
  GtkLabel *title, *value, *detail;
  const char *card_id = ha_dashboard_string (card, "id");
  const char *icon_name = ha_dashboard_string (card, "icon");
  const char *val_str = ha_dashboard_string (card, "value");
  const char *det_str = ha_dashboard_string (card, "detail");
  gboolean available = ha_dashboard_bool (card, "available");
  gboolean active = ha_dashboard_bool (card, "active");
  gboolean pending = ha_dashboard_bool (card, "pending");
  gboolean locked = ha_dashboard_bool (card, "locked");
  gboolean can_act = available && !locked && !pending;
  JsonArray *actions = ha_dashboard_array (card, "actions");
  const char *primary_id = NULL;

  gtk_widget_add_css_class (tile, "bento-device-card");
  if (active)
    gtk_widget_add_css_class (tile, "active");
  if (!available)
    gtk_widget_add_css_class (tile, "unavailable");
  if (pending)
    gtk_widget_add_css_class (tile, "pending");

  icon = GTK_IMAGE (gtk_image_new_from_icon_name (*icon_name ? icon_name : "kukui-sensor-symbolic"));
  gtk_image_set_pixel_size (icon, 20);
  title = make_label (ha_dashboard_string (card, "title"), "bento-card-head", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (header), GTK_WIDGET (icon));
  gtk_box_append (GTK_BOX (header), GTK_WIDGET (title));
  gtk_box_append (GTK_BOX (tile), header);

  value = make_label (*val_str ? val_str : "--", "bento-device-value", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (tile), GTK_WIDGET (value));

  detail = make_label (*det_str ? det_str : " ", "bento-card-meta", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (footer), GTK_WIDGET (detail));

  for (guint a = 0; actions != NULL && a < json_array_get_length (actions); a++) {
    JsonObject *act = json_array_get_object_element (actions, a);
    const char *act_id = ha_dashboard_string (act, "id");
    const char *act_icon = ha_dashboard_string (act, "icon");
    GtkWidget *btn = gtk_button_new_from_icon_name (*act_icon ? act_icon : "kukui-power-symbolic");

    if (ha_dashboard_bool (act, "primary") && primary_id == NULL)
      primary_id = act_id;

    gtk_widget_add_css_class (btn, "bento-action-btn");
    gtk_widget_set_sensitive (btn, can_act);
    g_object_set_data_full (G_OBJECT (btn),
                            "ha-action-payload",
                            build_action_payload (card_id, act_id),
                            g_free);
    g_signal_connect (btn, "clicked", G_CALLBACK (on_card_action_clicked), dash);
    gtk_box_append (GTK_BOX (actions_box), btn);
  }

  gtk_box_append (GTK_BOX (footer), actions_box);
  gtk_box_append (GTK_BOX (tile), footer);

  if (can_act && primary_id != NULL) {
    GtkGesture *click = gtk_gesture_click_new ();
    g_object_set_data_full (G_OBJECT (tile),
                            "ha-primary-payload",
                            build_action_payload (card_id, primary_id),
                            g_free);
    g_signal_connect (click, "released", G_CALLBACK (on_card_primary_released), dash);
    gtk_widget_add_controller (tile, GTK_EVENT_CONTROLLER (click));
  }

  return tile;
}

static void
sync_nav_buttons (HaLayerDashboard *dash, JsonArray *pages, const char *active_id)
{
  g_autoptr (GString) sig = g_string_new ("");
  GtkWidget *child;

  for (guint p = 0; pages != NULL && p < json_array_get_length (pages); p++) {
    JsonObject *page = json_array_get_object_element (pages, p);
    g_string_append_printf (sig, "%s:%s|",
                            ha_dashboard_string (page, "id"),
                            ha_dashboard_string (page, "title"));
  }

  if (g_strcmp0 (sig->str, dash->nav_sig) != 0) {
    g_free (dash->nav_sig);
    dash->nav_sig = g_strdup (sig->str);

    while ((child = gtk_widget_get_first_child (dash->nav_box)) != NULL)
      gtk_box_remove (GTK_BOX (dash->nav_box), child);

    for (guint p = 0; pages != NULL && p < json_array_get_length (pages); p++) {
      JsonObject *page = json_array_get_object_element (pages, p);
      const char *pid = ha_dashboard_string (page, "id");
      const char *ptitle = ha_dashboard_string (page, "title");
      GtkWidget *btn = gtk_button_new_with_label (*ptitle ? ptitle : pid);
      gtk_widget_add_css_class (btn, "ha-pill-button");
      g_object_set_data_full (G_OBJECT (btn), "ha-page-id", g_strdup (pid), g_free);
      g_signal_connect (btn, "clicked", G_CALLBACK (on_page_tab_clicked), dash);
      gtk_box_append (GTK_BOX (dash->nav_box), btn);
    }
  }

  for (child = gtk_widget_get_first_child (dash->nav_box);
       child != NULL;
       child = gtk_widget_get_next_sibling (child)) {
    const char *pid = g_object_get_data (G_OBJECT (child), "ha-page-id");
    if (g_strcmp0 (pid, active_id) == 0)
      gtk_widget_add_css_class (child, "active");
    else
      gtk_widget_remove_css_class (child, "active");
  }
}

static void
render_active_page (HaLayerDashboard *dash)
{
  JsonObject *root, *page;
  JsonArray *pages, *cards;

  if (dash->model == NULL || dash->model->root == NULL)
    return;

  root = json_node_get_object (dash->model->root);
  pages = ha_dashboard_array (root, "pages");
  if (pages == NULL || json_array_get_length (pages) == 0)
    return;

  page = json_array_get_object_element (pages, 0);
  for (guint p = 0; p < json_array_get_length (pages); p++) {
    JsonObject *cand = json_array_get_object_element (pages, p);
    if (g_strcmp0 (dash->page_id, ha_dashboard_string (cand, "id")) == 0) {
      page = cand;
      break;
    }
  }

  sync_nav_buttons (dash, pages, ha_dashboard_string (page, "id"));
  gtk_flow_box_remove_all (dash->grid);

  cards = ha_dashboard_array (page, "cards");
  for (guint c = 0; cards != NULL && c < json_array_get_length (cards); c++) {
    JsonObject *card = json_array_get_object_element (cards, c);
    gtk_flow_box_append (dash->grid, build_device_tile (dash, card));
  }
}

static void
on_dashboard_dir_changed (GFileMonitor      *monitor,
                          GFile             *file,
                          GFile             *other_file,
                          GFileMonitorEvent  event_type,
                          HaLayerDashboard  *dash)
{
  g_autofree char *name = NULL;
  (void) monitor;
  (void) other_file;
  (void) event_type;

  name = file != NULL ? g_file_get_basename (file) : NULL;
  if (name == NULL || g_strcmp0 (name, "dashboard.json") == 0)
    ha_layer_dashboard_refresh (dash);
}

static GtkWidget *
make_dock_action_button (const char       *icon_name,
                        const char       *system_action,
                        const char       *tooltip,
                        HaLayerDashboard *dash)
{
  GtkWidget *btn = gtk_button_new_from_icon_name (icon_name);
  gtk_widget_add_css_class (btn, "bento-action-btn");
  gtk_widget_set_tooltip_text (btn, tooltip);
  g_object_set_data_full (G_OBJECT (btn), "ha-system-action", g_strdup (system_action), g_free);
  g_signal_connect (btn, "clicked", G_CALLBACK (on_system_action_clicked), dash);
  return btn;
}

static GtkWidget *
build_hero_cards (HaLayerDashboard *dash)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *hero = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
  GtkWidget *weather_card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *weather_top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *home_card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *home_top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);

  gtk_box_set_homogeneous (GTK_BOX (hero), TRUE);

  gtk_widget_add_css_class (weather_card, "bento-card");
  gtk_widget_add_css_class (weather_card, "bento-hero-weather");
  dash->weather_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("kukui-weather-sunny-symbolic"));
  gtk_image_set_pixel_size (dash->weather_icon, 26);
  dash->weather_cond = make_label (zh ? "实时天气" : "Weather", "bento-card-head", PANGO_ELLIPSIZE_END, FALSE);
  GtkWidget *weather_caption = GTK_WIDGET (make_label (zh ? "户外环境" : "Outdoor", "bento-card-caption", PANGO_ELLIPSIZE_END, FALSE));
  gtk_widget_set_hexpand (weather_caption, FALSE);
  gtk_widget_set_halign (weather_caption, GTK_ALIGN_END);
  gtk_box_append (GTK_BOX (weather_top), GTK_WIDGET (dash->weather_icon));
  gtk_box_append (GTK_BOX (weather_top), GTK_WIDGET (dash->weather_cond));
  gtk_box_append (GTK_BOX (weather_top), weather_caption);
  dash->weather_temp = make_label ("--°", "bento-hero-temp", PANGO_ELLIPSIZE_END, FALSE);
  dash->weather_detail = make_label ("", "bento-card-meta", PANGO_ELLIPSIZE_END, FALSE);
  dash->weather_hint = make_label ("", "bento-card-caption", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (weather_card), weather_top);
  gtk_box_append (GTK_BOX (weather_card), GTK_WIDGET (dash->weather_temp));
  gtk_box_append (GTK_BOX (weather_card), GTK_WIDGET (dash->weather_detail));
  gtk_box_append (GTK_BOX (weather_card), GTK_WIDGET (dash->weather_hint));

  gtk_widget_add_css_class (home_card, "bento-card");
  gtk_widget_add_css_class (home_card, "bento-hero-home");
  dash->home_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("kukui-climate-symbolic"));
  gtk_image_set_pixel_size (dash->home_icon, 24);
  dash->home_title = make_label (zh ? "我的家" : "My Home", "bento-card-head", PANGO_ELLIPSIZE_END, FALSE);
  dash->home_dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (dash->home_dot, 8, 8);
  gtk_widget_set_valign (dash->home_dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (dash->home_dot, "ha-status-dot");
  gtk_box_append (GTK_BOX (home_top), GTK_WIDGET (dash->home_icon));
  gtk_box_append (GTK_BOX (home_top), GTK_WIDGET (dash->home_title));
  gtk_box_append (GTK_BOX (home_top), dash->home_dot);
  dash->home_temp = make_label ("--°", "bento-hero-temp", PANGO_ELLIPSIZE_END, FALSE);
  dash->home_detail = make_label ("", "bento-card-meta", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (home_card), home_top);
  gtk_box_append (GTK_BOX (home_card), GTK_WIDGET (dash->home_temp));
  gtk_box_append (GTK_BOX (home_card), GTK_WIDGET (make_label (zh ? "室内环境" : "Indoor climate", "bento-card-caption", PANGO_ELLIPSIZE_END, FALSE)));
  gtk_box_append (GTK_BOX (home_card), GTK_WIDGET (dash->home_detail));

  gtk_box_append (GTK_BOX (hero), weather_card);
  gtk_box_append (GTK_BOX (hero), home_card);
  dash->hero_box = hero;
  return hero;
}

HaLayerDashboard *
ha_layer_dashboard_new (GtkApplication             *app,
                        gboolean                    windowed,
                        HaDashboardOverlayAction    on_open_controls,
                        HaDashboardOverlayAction    on_open_apps,
                        HaDashboardSummaryCallback  on_summary,
                        gpointer                    user_data)
{
  HaLayerDashboard *dash = g_new0 (HaLayerDashboard, 1);
  gboolean zh = ha_i18n_language_is_zh ();
  const char *configured = g_getenv ("KUKUI_DASHBOARD_FILE");
  g_autofree char *parent = NULL;
  g_autoptr (GFile) dir = NULL;
  GtkWidget *scroll, *dock_wrap, *dock, *apps_btn, *ctrl_btn;

  dash->cancellable = g_cancellable_new ();
  dash->on_open_controls = on_open_controls;
  dash->on_open_apps = on_open_apps;
  dash->on_summary = on_summary;
  dash->user_data = user_data;
  dash->path = (configured != NULL && *configured != '\0')
    ? g_strdup (configured)
    : g_build_filename (g_get_user_state_dir (), "kukui-display", "dashboard.json", NULL);

  dash->window = GTK_WINDOW (gtk_application_window_new (app));
  gtk_window_set_title (dash->window, "ha-shell-dashboard");
  gtk_window_set_decorated (dash->window, FALSE);
  gtk_window_set_default_size (dash->window, 1180, 760);
  gtk_widget_add_css_class (GTK_WIDGET (dash->window), "ha-dashboard-window");

  if (!windowed && gtk_layer_is_supported ()) {
    gtk_layer_init_for_window (dash->window);
    gtk_layer_set_namespace (dash->window, "ha-shell-dashboard");
    gtk_layer_set_layer (dash->window, GTK_LAYER_SHELL_LAYER_BOTTOM);
    gtk_layer_set_anchor (dash->window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor (dash->window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor (dash->window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor (dash->window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_exclusive_zone (dash->window, 0);
    gtk_layer_set_keyboard_mode (dash->window,
                                 gtk_layer_get_protocol_version () >= 4
                                   ? GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND
                                   : GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
  }

  dash->root_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
  gtk_widget_add_css_class (dash->root_box, "ha-dashboard-bg");

  gtk_box_append (GTK_BOX (dash->root_box), build_hero_cards (dash));

  dash->empty_label = make_label (zh ? "正在等待 kukui-display dashboard.json…" : "Waiting for kukui-display dashboard.json…",
                                  "bento-card-meta",
                                  PANGO_ELLIPSIZE_NONE,
                                  TRUE);
  gtk_box_append (GTK_BOX (dash->root_box), GTK_WIDGET (dash->empty_label));

  dash->grid = GTK_FLOW_BOX (gtk_flow_box_new ());
  gtk_flow_box_set_selection_mode (dash->grid, GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous (dash->grid, TRUE);
  gtk_flow_box_set_min_children_per_line (dash->grid, 2);
  gtk_flow_box_set_max_children_per_line (dash->grid, 3);
  gtk_flow_box_set_column_spacing (dash->grid, 12);
  gtk_flow_box_set_row_spacing (dash->grid, 12);

  scroll = gtk_scrolled_window_new ();
  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), GTK_WIDGET (dash->grid));
  gtk_box_append (GTK_BOX (dash->root_box), scroll);

  dock_wrap = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_halign (dock_wrap, GTK_ALIGN_CENTER);
  dock = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class (dock, "ha-glass-dock");

  dash->nav_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_box_append (GTK_BOX (dock), dash->nav_box);

  dash->btn_mute = make_dock_action_button ("audio-volume-muted-symbolic", "speaker_mute", zh ? "静音 / 取消静音" : "Mute", dash);
  dash->btn_night = make_dock_action_button ("weather-clear-night-symbolic", "night_mode", zh ? "夜间模式" : "Night mode", dash);
  gtk_box_append (GTK_BOX (dock), dash->btn_mute);
  gtk_box_append (GTK_BOX (dock), dash->btn_night);
  gtk_box_append (GTK_BOX (dock), make_dock_action_button ("list-remove-symbolic", "volume_down", zh ? "减小音量" : "Volume down", dash));
  gtk_box_append (GTK_BOX (dock), make_dock_action_button ("list-add-symbolic", "volume_up", zh ? "增大音量" : "Volume up", dash));
  gtk_box_append (GTK_BOX (dock), make_dock_action_button ("view-refresh-symbolic", "refresh", zh ? "刷新" : "Refresh", dash));

  apps_btn = gtk_button_new_with_label (zh ? "应用" : "Apps");
  gtk_widget_add_css_class (apps_btn, "ha-pill-button");
  g_signal_connect (apps_btn, "clicked", G_CALLBACK (on_apps_clicked), dash);
  gtk_box_append (GTK_BOX (dock), apps_btn);

  ctrl_btn = gtk_button_new_with_label (zh ? "控制" : "Controls");
  gtk_widget_add_css_class (ctrl_btn, "ha-pill-button");
  g_signal_connect (ctrl_btn, "clicked", G_CALLBACK (on_controls_clicked), dash);
  gtk_box_append (GTK_BOX (dock), ctrl_btn);

  gtk_box_append (GTK_BOX (dock_wrap), dock);
  gtk_box_append (GTK_BOX (dash->root_box), dock_wrap);

  if (!windowed) {
    gtk_window_set_child (dash->window, dash->root_box);
    gtk_window_present (dash->window);
  }

  parent = g_path_get_dirname (dash->path);
  dir = g_file_new_for_path (parent);
  dash->monitor = g_file_monitor_directory (dir, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
  if (dash->monitor != NULL)
    g_signal_connect (dash->monitor, "changed", G_CALLBACK (on_dashboard_dir_changed), dash);

  ha_layer_dashboard_refresh (dash);
  return dash;
}

void
ha_layer_dashboard_free (HaLayerDashboard *dash)
{
  if (dash == NULL)
    return;

  if (dash->cancellable != NULL)
    g_cancellable_cancel (dash->cancellable);
  if (dash->monitor != NULL)
    g_file_monitor_cancel (dash->monitor);
  g_clear_object (&dash->monitor);
  g_clear_object (&dash->cancellable);
  g_clear_pointer (&dash->model, ha_dashboard_model_free);
  g_free (dash->path);
  g_free (dash->page_id);
  g_free (dash->nav_sig);
  if (dash->window != NULL)
    gtk_window_destroy (dash->window);
  g_free (dash);
}

GtkWindow *
ha_layer_dashboard_get_window (HaLayerDashboard *dash)
{
  g_return_val_if_fail (dash != NULL, NULL);
  return dash->window;
}

GtkWidget *
ha_layer_dashboard_get_root_widget (HaLayerDashboard *dash)
{
  g_return_val_if_fail (dash != NULL, NULL);
  return dash->root_box;
}

void
ha_layer_dashboard_refresh (HaLayerDashboard *dash)
{
  g_autofree char *contents = NULL;
  g_autoptr (GError) error = NULL;
  HaDashboardModel *parsed;
  JsonObject *root, *weather, *room, *sys;
  struct stat st;
  gint64 mtime_sec = -1, mtime_nsec = -1, sz = -1;
  gboolean zh = ha_i18n_language_is_zh ();
  g_autofree char *weather_pill = NULL;

  g_return_if_fail (dash != NULL);

  if (stat (dash->path, &st) == 0) {
    mtime_sec = (gint64) st.st_mtim.tv_sec;
    mtime_nsec = (gint64) st.st_mtim.tv_nsec;
    sz = (gint64) st.st_size;
    if (dash->file_seen && dash->available &&
        dash->file_mtime_sec == mtime_sec &&
        dash->file_mtime_nsec == mtime_nsec &&
        dash->file_size == sz)
      return;
  }

  dash->file_seen = TRUE;
  dash->file_mtime_sec = mtime_sec;
  dash->file_mtime_nsec = mtime_nsec;
  dash->file_size = sz;

  if (!g_file_get_contents (dash->path, &contents, NULL, &error) ||
      (parsed = ha_dashboard_model_parse (contents, &error)) == NULL) {
    dash->available = FALSE;
    gtk_widget_set_visible (GTK_WIDGET (dash->empty_label), TRUE);
    if (dash->on_summary != NULL)
      dash->on_summary (FALSE, NULL, zh ? "HA 离线" : "HA offline", dash->user_data);
    return;
  }

  g_clear_pointer (&dash->model, ha_dashboard_model_free);
  dash->model = parsed;
  dash->available = TRUE;
  gtk_widget_set_visible (GTK_WIDGET (dash->empty_label), FALSE);

  root = json_node_get_object (parsed->root);
  weather = ha_dashboard_object (root, "weather");
  room = ha_dashboard_object (root, "room");
  sys = ha_dashboard_object (root, "system");
  gboolean ha_live = ha_dashboard_bool (root, "ha_available");

  if (weather != NULL) {
    const char *wicon = ha_dashboard_string (weather, "icon");
    const char *wcond = ha_dashboard_string (weather, "condition");
    const char *wtemp = ha_dashboard_string (weather, "temperature");
    gtk_image_set_from_icon_name (dash->weather_icon, *wicon ? wicon : "kukui-weather-sunny-symbolic");
    gtk_label_set_text (dash->weather_cond, *wcond ? wcond : (zh ? "实时天气" : "Weather"));
    gtk_label_set_text (dash->weather_temp, *wtemp ? wtemp : "--°");
    gtk_label_set_text (dash->weather_detail, ha_dashboard_string (weather, "detail"));
    gtk_label_set_text (dash->weather_hint, ha_dashboard_string (weather, "hint"));
    weather_pill = g_strdup_printf ("%s %s", *wcond ? wcond : "", *wtemp ? wtemp : "");
  }

  if (room != NULL) {
    const char *ricon = ha_dashboard_string (room, "icon");
    const char *rtitle = ha_dashboard_string (room, "title");
    const char *rtemp = ha_dashboard_string (room, "temperature");
    g_autofree char *heading = *rtitle
      ? g_strdup_printf ("%s · %s", zh ? "我的家" : "My Home", rtitle)
      : g_strdup (zh ? "我的家" : "My Home");
    gtk_image_set_from_icon_name (dash->home_icon, *ricon ? ricon : "kukui-climate-symbolic");
    gtk_label_set_text (dash->home_title, heading);
    gtk_label_set_text (dash->home_temp, *rtemp ? rtemp : "--°");
    gtk_label_set_text (dash->home_detail, ha_dashboard_string (room, "detail"));
  }

  if (ha_live)
    gtk_widget_add_css_class (dash->home_dot, "connected");
  else
    gtk_widget_remove_css_class (dash->home_dot, "connected");

  if (sys != NULL) {
    if (ha_dashboard_bool (sys, "audio_muted"))
      gtk_widget_add_css_class (dash->btn_mute, "active");
    else
      gtk_widget_remove_css_class (dash->btn_mute, "active");
    if (ha_dashboard_bool (sys, "night_mode"))
      gtk_widget_add_css_class (dash->btn_night, "active");
    else
      gtk_widget_remove_css_class (dash->btn_night, "active");
  }

  render_active_page (dash);

  if (dash->on_summary != NULL) {
    const char *sys_summary = sys != NULL ? ha_dashboard_string (sys, "summary") : "";
    dash->on_summary (ha_live, weather_pill, sys_summary, dash->user_data);
  }
}

void
ha_layer_dashboard_set_night_mode (HaLayerDashboard *dash, gboolean night_mode)
{
  g_return_if_fail (dash != NULL);
  if (night_mode)
    gtk_widget_add_css_class (dash->btn_night, "active");
  else
    gtk_widget_remove_css_class (dash->btn_night, "active");
}
