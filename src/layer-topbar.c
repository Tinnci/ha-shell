#include "layer-topbar.h"

#include "ha-i18n.h"

#include <gtk4-layer-shell.h>
#include <math.h>

struct _HaLayerTopbar {
  GtkWindow *window;
  gboolean windowed;
  GtkWidget *outer_overlay;
  GtkWidget *dusk_bar;
  GtkWidget *bar;
  GtkWidget *left_box;
  GtkLabel *clock_label;
  GtkLabel *date_label;
  GtkWidget *home_btn;
  GtkLabel *home_label;
  GtkWidget *alert_btn;
  GtkLabel *alert_label;
  GtkWidget *ha_dot;
  GtkWidget *voice_button;
  GtkLabel *voice_label;
  GtkWidget *sys_btn;
  GtkWidget *wifi_icon;
  GtkWidget *batt_icon;
  GtkLabel *batt_label;
  guint running_count;
  gboolean ha_live;
  gboolean status_seen;
  gboolean voice_active;
  gboolean low_battery;
  gboolean dusk_cue;
  int battery_percent;
  HaTopbarActionFunc on_control_center;
  HaTopbarActionFunc on_voice_clicked;
  HaTopbarActionFunc on_settings_clicked;
  HaTopbarActionFunc on_home_clicked;
  HaTopbarActionFunc on_layout_clicked;
  gpointer home_user_data;
  gpointer layout_user_data;
  gpointer user_data;
};

static void
on_cc_button_clicked (GtkButton *button, HaLayerTopbar *topbar)
{
  (void) button;
  if (topbar->on_control_center != NULL)
    topbar->on_control_center (topbar->user_data);
}

static void
on_voice_button_clicked (GtkButton *button, HaLayerTopbar *topbar)
{
  (void) button;
  if (topbar->on_voice_clicked != NULL)
    topbar->on_voice_clicked (topbar->user_data);
}

static void
on_home_button_clicked (GtkButton *button, HaLayerTopbar *topbar)
{
  (void) button;
  if (topbar->on_home_clicked != NULL)
    topbar->on_home_clicked (topbar->home_user_data);
}

static void
on_topbar_drag_end (GtkGestureDrag *gesture,
                    double          offset_x,
                    double          offset_y,
                    HaLayerTopbar  *topbar)
{
  (void) gesture;
  if (offset_y >= 28.0 && fabs (offset_y) > fabs (offset_x) && topbar->on_control_center != NULL)
    topbar->on_control_center (topbar->user_data);
}

static void
sync_topbar_mode (HaLayerTopbar *topbar)
{
  gboolean app_mode;
  gboolean ha_offline;
  gboolean show_alert;
  gboolean show_bar;
  gboolean need_visible;
  gboolean zh;

  if (topbar == NULL || topbar->window == NULL || topbar->bar == NULL)
    return;

  zh = ha_i18n_language_is_zh ();
  app_mode = topbar->running_count > 0;
  ha_offline = topbar->status_seen && !topbar->ha_live;
  show_alert = !app_mode && (ha_offline || topbar->low_battery);
  show_bar = app_mode || topbar->voice_active || show_alert;
  need_visible = show_bar || topbar->dusk_cue;

  if (topbar->left_box != NULL)
    gtk_widget_set_visible (topbar->left_box, app_mode);
  if (topbar->sys_btn != NULL)
    gtk_widget_set_visible (topbar->sys_btn, app_mode);
  if (topbar->voice_button != NULL)
    gtk_widget_set_visible (topbar->voice_button, topbar->voice_active);

  if (topbar->alert_btn != NULL && topbar->alert_label != NULL) {
    if (show_alert) {
      g_autofree char *txt = ha_offline
        ? g_strdup (zh ? "HA 离线" : "HA Offline")
        : g_strdup_printf (zh ? "低电量 %d%%" : "Battery %d%%", topbar->battery_percent);
      gtk_label_set_text (topbar->alert_label, txt);
      gtk_widget_set_visible (topbar->alert_btn, TRUE);
    } else {
      gtk_widget_set_visible (topbar->alert_btn, FALSE);
    }
  }

  if (topbar->dusk_bar != NULL) {
    gtk_widget_set_visible (topbar->dusk_bar, topbar->dusk_cue);
    if (topbar->dusk_cue)
      gtk_widget_add_css_class (topbar->dusk_bar, "hv-dusk-active");
    else
      gtk_widget_remove_css_class (topbar->dusk_bar, "hv-dusk-active");
  }

  if (app_mode)
    gtk_widget_add_css_class (topbar->bar, "ha-topbar-app-mode");
  else
    gtk_widget_remove_css_class (topbar->bar, "ha-topbar-app-mode");

  gtk_widget_set_visible (topbar->bar, show_bar);
  if (!topbar->windowed && gtk_layer_is_supported ()) {
    if (app_mode)
      gtk_layer_auto_exclusive_zone_enable (topbar->window);
    else
      gtk_layer_set_exclusive_zone (topbar->window, 0);
    gtk_widget_set_visible (GTK_WIDGET (topbar->window), need_visible);
    if (need_visible)
      gtk_window_present (topbar->window);
  } else if (topbar->outer_overlay != NULL) {
    gtk_widget_set_visible (topbar->outer_overlay, need_visible);
  }
}

HaLayerTopbar *
ha_layer_topbar_new (GtkApplication     *app,
                     gboolean            windowed,
                     HaTopbarActionFunc  on_control_center,
                     HaTopbarActionFunc  on_voice_clicked,
                     HaTopbarActionFunc  on_settings_clicked,
                     gpointer            user_data)
{
  HaLayerTopbar *topbar = g_new0 (HaLayerTopbar, 1);
  GtkWidget *bar, *left_box, *right_box, *sys_box;
  gboolean zh = ha_i18n_language_is_zh ();

  topbar->windowed = windowed;
  topbar->on_control_center = on_control_center;
  topbar->on_voice_clicked = on_voice_clicked;
  topbar->on_settings_clicked = on_settings_clicked;
  (void) on_settings_clicked;
  topbar->user_data = user_data;

  topbar->window = GTK_WINDOW (gtk_application_window_new (app));
  gtk_window_set_title (topbar->window, "ha-shell-topbar");
  gtk_window_set_decorated (topbar->window, FALSE);
  gtk_window_set_default_size (topbar->window, windowed ? 1024 : 0, 40);
  gtk_widget_add_css_class (GTK_WIDGET (topbar->window), "ha-topbar-window");

  if (!windowed && gtk_layer_is_supported ()) {
    gtk_layer_init_for_window (topbar->window);
    gtk_layer_set_namespace (topbar->window, "ha-shell-topbar");
    gtk_layer_set_layer (topbar->window, GTK_LAYER_SHELL_LAYER_TOP);
    gtk_layer_set_anchor (topbar->window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor (topbar->window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor (topbar->window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_exclusive_zone (topbar->window, 0);
    gtk_layer_set_keyboard_mode (topbar->window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
  }

  bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  topbar->bar = bar;
  gtk_widget_add_css_class (bar, "ha-topbar-bar");

  left_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  topbar->left_box = left_box;
  gtk_widget_set_hexpand (left_box, TRUE);

  topbar->clock_label = GTK_LABEL (gtk_label_new ("--:--"));
  gtk_widget_add_css_class (GTK_WIDGET (topbar->clock_label), "ha-topbar-clock");
  topbar->date_label = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (topbar->date_label), "ha-topbar-date");
  gtk_box_append (GTK_BOX (left_box), GTK_WIDGET (topbar->clock_label));
  gtk_box_append (GTK_BOX (left_box), GTK_WIDGET (topbar->date_label));

  {
    GtkWidget *hbox = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *hic = gtk_image_new_from_icon_name ("go-home-symbolic");
    gtk_image_set_pixel_size (GTK_IMAGE (hic), 14);
    topbar->home_btn = gtk_button_new ();
    gtk_widget_add_css_class (topbar->home_btn, "ha-pill-button");
    gtk_widget_add_css_class (topbar->home_btn, "ha-home-pill");
    topbar->home_label = GTK_LABEL (gtk_label_new (zh ? "返回桌面" : "Home"));
    gtk_box_append (GTK_BOX (hbox), hic);
    gtk_box_append (GTK_BOX (hbox), GTK_WIDGET (topbar->home_label));
    gtk_button_set_child (GTK_BUTTON (topbar->home_btn), hbox);
    gtk_widget_set_visible (topbar->home_btn, FALSE);
    g_signal_connect (topbar->home_btn, "clicked", G_CALLBACK (on_home_button_clicked), topbar);
    gtk_box_append (GTK_BOX (left_box), topbar->home_btn);
  }

  right_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_hexpand (right_box, TRUE);
  gtk_widget_set_halign (right_box, GTK_ALIGN_END);
  gtk_widget_set_valign (right_box, GTK_ALIGN_CENTER);

  topbar->alert_btn = gtk_button_new ();
  gtk_widget_add_css_class (topbar->alert_btn, "ha-pill-button");
  gtk_widget_add_css_class (topbar->alert_btn, "ha-topbar-alert-pill");
  topbar->alert_label = GTK_LABEL (gtk_label_new (""));
  gtk_button_set_child (GTK_BUTTON (topbar->alert_btn), GTK_WIDGET (topbar->alert_label));
  gtk_widget_set_visible (topbar->alert_btn, FALSE);
  g_signal_connect (topbar->alert_btn, "clicked", G_CALLBACK (on_cc_button_clicked), topbar);
  gtk_box_append (GTK_BOX (right_box), topbar->alert_btn);

  topbar->voice_button = gtk_button_new ();
  gtk_widget_add_css_class (topbar->voice_button, "ha-pill-button");
  gtk_widget_add_css_class (topbar->voice_button, "active");
  topbar->voice_label = GTK_LABEL (gtk_label_new (zh ? "语音助手" : "Voice"));
  gtk_label_set_ellipsize (topbar->voice_label, PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (topbar->voice_label, 24);
  gtk_button_set_child (GTK_BUTTON (topbar->voice_button), GTK_WIDGET (topbar->voice_label));
  gtk_widget_set_visible (topbar->voice_button, FALSE);
  g_signal_connect (topbar->voice_button, "clicked", G_CALLBACK (on_voice_button_clicked), topbar);
  gtk_box_append (GTK_BOX (right_box), topbar->voice_button);

  topbar->sys_btn = gtk_button_new ();
  gtk_widget_add_css_class (topbar->sys_btn, "ha-pill-button");
  gtk_widget_add_css_class (topbar->sys_btn, "ha-topbar-sys-btn");
  sys_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  topbar->ha_dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (topbar->ha_dot, 8, 8);
  gtk_widget_set_valign (topbar->ha_dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (topbar->ha_dot, "ha-status-dot");
  topbar->wifi_icon = gtk_image_new_from_icon_name ("network-wireless-offline-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (topbar->wifi_icon), 14);
  topbar->batt_icon = gtk_image_new_from_icon_name ("battery-full-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (topbar->batt_icon), 14);
  topbar->batt_label = GTK_LABEL (gtk_label_new ("--%"));
  gtk_box_append (GTK_BOX (sys_box), topbar->ha_dot);
  gtk_box_append (GTK_BOX (sys_box), topbar->wifi_icon);
  gtk_box_append (GTK_BOX (sys_box), topbar->batt_icon);
  gtk_box_append (GTK_BOX (sys_box), GTK_WIDGET (topbar->batt_label));
  gtk_button_set_child (GTK_BUTTON (topbar->sys_btn), sys_box);
  gtk_widget_set_tooltip_text (topbar->sys_btn, zh ? "控制中心" : "Control Center");
  g_signal_connect (topbar->sys_btn, "clicked", G_CALLBACK (on_cc_button_clicked), topbar);
  gtk_box_append (GTK_BOX (right_box), topbar->sys_btn);

  gtk_box_append (GTK_BOX (bar), left_box);
  gtk_box_append (GTK_BOX (bar), right_box);
  {
    GtkGesture *down_drag = gtk_gesture_drag_new ();
    g_signal_connect (down_drag, "drag-end", G_CALLBACK (on_topbar_drag_end), topbar);
    gtk_widget_add_controller (bar, GTK_EVENT_CONTROLLER (down_drag));
  }
  {
    GtkWidget *outer = gtk_overlay_new ();
    topbar->outer_overlay = outer;
    topbar->dusk_bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_size_request (topbar->dusk_bar, -1, 2);
    gtk_widget_set_hexpand (topbar->dusk_bar, TRUE);
    gtk_widget_set_halign (topbar->dusk_bar, GTK_ALIGN_FILL);
    gtk_widget_set_valign (topbar->dusk_bar, GTK_ALIGN_START);
    gtk_widget_set_can_target (topbar->dusk_bar, FALSE);
    gtk_widget_add_css_class (topbar->dusk_bar, "hv-dusk-bar");
    gtk_widget_set_visible (topbar->dusk_bar, FALSE);
    gtk_overlay_set_child (GTK_OVERLAY (outer), bar);
    gtk_overlay_add_overlay (GTK_OVERLAY (outer), topbar->dusk_bar);
    gtk_window_set_child (topbar->window, outer);
  }
  sync_topbar_mode (topbar);

  return topbar;
}

void
ha_layer_topbar_free (HaLayerTopbar *topbar)
{
  if (topbar == NULL)
    return;
  if (topbar->window != NULL)
    gtk_window_destroy (topbar->window);
  g_free (topbar);
}

GtkWindow *
ha_layer_topbar_get_window (HaLayerTopbar *topbar)
{
  g_return_val_if_fail (topbar != NULL, NULL);
  return topbar->window;
}

void
ha_layer_topbar_update_clock (HaLayerTopbar *topbar,
                              const char    *time_text,
                              const char    *date_text)
{
  g_return_if_fail (topbar != NULL);
  if (time_text != NULL && g_strcmp0 (gtk_label_get_text (topbar->clock_label), time_text) != 0)
    gtk_label_set_text (topbar->clock_label, time_text);
  if (date_text != NULL && g_strcmp0 (gtk_label_get_text (topbar->date_label), date_text) != 0)
    gtk_label_set_text (topbar->date_label, date_text);
}

void
ha_layer_topbar_update_status (HaLayerTopbar *topbar,
                               gboolean       ha_live,
                               const char    *weather_text,
                               const char    *ha_text,
                               const char    *voice_text,
                               gboolean       voice_active)
{
  g_return_if_fail (topbar != NULL);
  (void) weather_text;

  topbar->ha_live = ha_live;
  topbar->status_seen = TRUE;
  if (ha_live)
    gtk_widget_add_css_class (topbar->ha_dot, "connected");
  else
    gtk_widget_remove_css_class (topbar->ha_dot, "connected");

  if (ha_text != NULL && *ha_text != '\0' && topbar->sys_btn != NULL)
    gtk_widget_set_tooltip_text (topbar->sys_btn, ha_text);

  if (voice_text != NULL && *voice_text != '\0' &&
      g_strcmp0 (gtk_label_get_text (topbar->voice_label), voice_text) != 0)
    gtk_label_set_text (topbar->voice_label, voice_text);

  if (voice_text != NULL || voice_active)
    topbar->voice_active = voice_active;

  sync_topbar_mode (topbar);
}

void
ha_layer_topbar_update_sys (HaLayerTopbar     *topbar,
                            const HaSysStatus *sys)
{
  g_autofree char *batt_txt = NULL;

  g_return_if_fail (topbar != NULL);
  if (sys == NULL)
    return;

  gtk_image_set_from_icon_name (GTK_IMAGE (topbar->wifi_icon),
                                ha_sys_status_wifi_icon (sys));

  gtk_image_set_from_icon_name (GTK_IMAGE (topbar->batt_icon),
                                ha_sys_status_battery_icon (sys));
  if (sys->has_battery && sys->battery_percent >= 0) {
    batt_txt = g_strdup_printf ("%s%d%%", sys->charging ? "⚡" : "", sys->battery_percent);
    topbar->battery_percent = sys->battery_percent;
    topbar->low_battery = (sys->battery_percent <= 15 && !sys->charging);
  } else {
    batt_txt = g_strdup ("AC");
    topbar->battery_percent = 100;
    topbar->low_battery = FALSE;
  }
  gtk_label_set_text (topbar->batt_label, batt_txt);
  sync_topbar_mode (topbar);
}

void
ha_layer_topbar_set_home_callback (HaLayerTopbar      *topbar,
                                   HaTopbarActionFunc  on_home_clicked,
                                   gpointer            user_data)
{
  g_return_if_fail (topbar != NULL);
  topbar->on_home_clicked = on_home_clicked;
  topbar->home_user_data = user_data;
}

void
ha_layer_topbar_set_layout_callback (HaLayerTopbar      *topbar,
                                     HaTopbarActionFunc  on_layout_clicked,
                                     gpointer            user_data)
{
  g_return_if_fail (topbar != NULL);
  topbar->on_layout_clicked = on_layout_clicked;
  topbar->layout_user_data = user_data;
}

void
ha_layer_topbar_update_running_apps (HaLayerTopbar *topbar,
                                     guint          running_count)
{
  g_autofree char *txt = NULL;
  gboolean zh;

  g_return_if_fail (topbar != NULL);
  topbar->running_count = running_count;
  if (topbar->home_btn == NULL)
    return;

  if (running_count == 0) {
    gtk_widget_set_visible (topbar->home_btn, FALSE);
  } else {
    zh = ha_i18n_language_is_zh ();
    txt = g_strdup_printf (zh ? "返回桌面 (%u)" : "Home (%u)", running_count);
    gtk_label_set_text (topbar->home_label, txt);
    gtk_widget_set_visible (topbar->home_btn, TRUE);
  }
  sync_topbar_mode (topbar);
}

void
ha_layer_topbar_set_light_surface (HaLayerTopbar *topbar,
                                   gboolean       light)
{
  GtkWidget *win;
  GtkWidget *child;

  if (topbar == NULL || topbar->window == NULL)
    return;
  win = GTK_WIDGET (topbar->window);
  child = gtk_window_get_child (topbar->window);
  if (light) {
    gtk_widget_add_css_class (win, "ha-light-surface");
    if (child != NULL)
      gtk_widget_add_css_class (child, "ha-light-surface");
  } else {
    gtk_widget_remove_css_class (win, "ha-light-surface");
    if (child != NULL)
      gtk_widget_remove_css_class (child, "ha-light-surface");
  }
}

void
ha_layer_topbar_set_dusk_cue (HaLayerTopbar *topbar,
                              gboolean       active)
{
  g_return_if_fail (topbar != NULL);
  active = !!active;
  if (topbar->dusk_cue == active)
    return;
  topbar->dusk_cue = active;
  sync_topbar_mode (topbar);
}
