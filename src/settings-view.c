#include "settings-view.h"

#include "glass-card.h"
#include "glass-icon.h"
#include "ha-agent-client.h"
#include "ha-i18n.h"
#include "ha-type-scale.h"

#include <math.h>

struct _HaSettingsView {
  GtkWidget *root;
  GtkListBox *sidebar;
  GtkStack *content_stack;
  HaWallpaper *wallpaper;
  HaDbusCompat *dbus_compat;
  GCancellable *cancellable;
  guint wp_listener_id;

  /* Controls */
  GtkScale *bright_scale;
  GtkLabel *bright_val;
  AdwSwitchRow *night_glass_row;
  AdwSwitchRow *bedside_dim_row;
  AdwSwitchRow *high_contrast_row;
  AdwSwitchRow *reduced_motion_row;
  GtkScale *anim_speed_scale;
  GtkLabel *anim_speed_val;
  GtkDropDown *bento_layout_dropdown;
  GtkDropDown *standby_dropdown;
  GtkDropDown *standby_timeout_dropdown;
  GtkDropDown *photo_rotate_dropdown;

  /* Wallpaper studio */
  GtkDrawingArea *mini_preview;
  GtkScale *hue_scale;
  GtkScale *light_scale;
  GtkWidget *photos_flow;
  gboolean syncing;

  /* Diagnostics rows */
  AdwActionRow *row_docker;
  AdwActionRow *row_ha;
  AdwActionRow *row_voice;
  AdwActionRow *row_env;
  AdwSwitchRow *perf_hud_row;

  HaSettingsActionFunc on_close;
  HaSettingsActionFunc on_preview_standby;
  HaSettingsActionFunc on_open_voice;
  HaSettingsActionFunc on_open_apps;
  HaSettingsBoolFunc on_perf_hud_toggled;
  gpointer perf_user_data;
  gpointer user_data;
};

static const char *PAGE_NAMES[] = {
  "general",
  "display",
  "wallpaper",
  "ha",
  "about",
};

static const int STANDBY_TIMEOUT_VALUES[] = { 0, 60, 120, 300, 600 };
static const int PHOTO_ROTATE_VALUES[] = { 0, 60, 300, 900 };

static void
on_perf_hud_changed (GObject *obj, GParamSpec *pspec, HaSettingsView *s)
{
  (void) obj;
  (void) pspec;
  if (s->syncing || s->on_perf_hud_toggled == NULL || s->perf_hud_row == NULL)
    return;
  s->on_perf_hud_toggled (adw_switch_row_get_active (s->perf_hud_row), s->perf_user_data);
}

static guint
find_int_option (const int *vals, guint len, int target, guint fallback)
{
  for (guint i = 0; i < len; i++) {
    if (vals[i] == target)
      return i;
  }
  return fallback;
}

static void
on_agent_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (GError) error = NULL;
  (void) user_data;
  if (!ha_agent_client_post_path_finish (source, result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    g_warning ("ha-shell settings agent request failed: %s", error->message);
  }
}

static void
post_endpoint (HaSettingsView *s, const char *endpoint)
{
  ha_agent_client_post_path_async (G_OBJECT (s->root), endpoint, s->cancellable, on_agent_done, NULL);
}

static void
on_close_btn_clicked (GtkButton *btn, HaSettingsView *s)
{
  (void) btn;
  if (s->on_close != NULL)
    s->on_close (s->user_data);
}

static void
on_sidebar_row_selected (GtkListBox *box, GtkListBoxRow *row, HaSettingsView *s)
{
  int idx;
  (void) box;
  if (row == NULL)
    return;
  idx = gtk_list_box_row_get_index (row);
  if (idx >= 0 && idx < (int) G_N_ELEMENTS (PAGE_NAMES))
    gtk_stack_set_visible_child_name (s->content_stack, PAGE_NAMES[idx]);
}

static void
on_switch_phosh_clicked (GtkButton *btn, HaSettingsView *s)
{
  g_autoptr (GError) error = NULL;
  (void) btn;
  (void) s;
  if (!g_spawn_command_line_async ("/home/user/backups/switch-back-to-phosh.sh", &error) && error != NULL)
    g_warning ("Failed to launch Phosh switch script: %s", error->message);
}

static void
on_refresh_ha_clicked (GtkButton *btn, HaSettingsView *s)
{
  (void) btn;
  post_endpoint (s, "/refresh");
}

static void
set_settings_metric_label (GtkLabel *lbl, const char *raw)
{
  g_autofree char *markup = NULL;
  if (lbl == NULL)
    return;
  markup = ha_type_format_metric_markup (raw, 66, 2500);
  gtk_label_set_markup (lbl, markup);
}

static void
on_bright_changed (GtkRange *range, HaSettingsView *s)
{
  int v;
  g_autofree char *txt = NULL;
  if (s->syncing)
    return;
  v = (int) gtk_range_get_value (range);
  txt = g_strdup_printf ("%d%%", v);
  set_settings_metric_label (s->bright_val, txt);
  if (s->dbus_compat != NULL)
    ha_dbus_compat_set_brightness (s->dbus_compat, v);
}

static void
on_night_glass_toggled (GObject *obj, GParamSpec *pspec, HaSettingsView *s)
{
  (void) pspec;
  if (s->syncing || s->wallpaper == NULL)
    return;
  ha_wallpaper_set_night_glass (s->wallpaper, adw_switch_row_get_active (ADW_SWITCH_ROW (obj)));
  ha_wallpaper_save_prefs (s->wallpaper);
}

static void
on_bedside_dim_toggled (GObject *obj, GParamSpec *pspec, HaSettingsView *s)
{
  (void) pspec;
  if (s->syncing || s->wallpaper == NULL)
    return;
  ha_wallpaper_set_bedside_night_dim (s->wallpaper, adw_switch_row_get_active (ADW_SWITCH_ROW (obj)));
  ha_wallpaper_save_prefs (s->wallpaper);
}

static void
on_high_contrast_toggled (GObject *obj, GParamSpec *pspec, HaSettingsView *s)
{
  (void) pspec;
  if (s->syncing || s->wallpaper == NULL)
    return;
  ha_wallpaper_set_high_contrast_care (s->wallpaper, adw_switch_row_get_active (ADW_SWITCH_ROW (obj)));
  ha_wallpaper_save_prefs (s->wallpaper);
}

static void
on_reduced_motion_toggled (GObject *obj, GParamSpec *pspec, HaSettingsView *s)
{
  (void) pspec;
  if (s->syncing || s->wallpaper == NULL)
    return;
  ha_wallpaper_set_reduced_motion (s->wallpaper, adw_switch_row_get_active (ADW_SWITCH_ROW (obj)));
  ha_wallpaper_save_prefs (s->wallpaper);
}

static void
on_anim_speed_changed (GtkRange *range, HaSettingsView *s)
{
  double v;
  double snapped;
  g_autofree char *txt = NULL;

  v = gtk_range_get_value (range);
  snapped = CLAMP (round (v * 20.0) / 20.0, 0.25, 2.50);
  txt = g_strdup_printf ("%.2f×", snapped);
  set_settings_metric_label (s->anim_speed_val, txt);
  if (s->syncing || s->wallpaper == NULL)
    return;
  ha_wallpaper_set_animation_speed (s->wallpaper, snapped);
  ha_wallpaper_save_prefs (s->wallpaper);
}

static void
on_bento_layout_changed (GObject *obj, GParamSpec *pspec, HaSettingsView *s)
{
  guint sel;
  (void) pspec;
  if (s->syncing || s->wallpaper == NULL)
    return;
  sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (obj));
  ha_wallpaper_set_bento_layout (s->wallpaper, (HaBentoLayout) MIN (sel, 5u));
  ha_wallpaper_save_prefs (s->wallpaper);
}

static void
on_standby_style_changed (GObject *obj, GParamSpec *pspec, HaSettingsView *s)
{
  guint sel;
  (void) pspec;
  if (s->syncing || s->wallpaper == NULL)
    return;
  sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (obj));
  ha_wallpaper_set_standby_style (s->wallpaper, (HaStandbyStyle) MIN (sel, 4u));
  ha_wallpaper_save_prefs (s->wallpaper);
}

static void
on_standby_timeout_changed (GObject *obj, GParamSpec *pspec, HaSettingsView *s)
{
  guint sel;
  (void) pspec;
  if (s->syncing || s->wallpaper == NULL)
    return;
  sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (obj));
  sel = MIN (sel, (guint) G_N_ELEMENTS (STANDBY_TIMEOUT_VALUES) - 1);
  ha_wallpaper_set_standby_timeout_s (s->wallpaper, STANDBY_TIMEOUT_VALUES[sel]);
  ha_wallpaper_save_prefs (s->wallpaper);
}

static void
on_photo_rotate_changed (GObject *obj, GParamSpec *pspec, HaSettingsView *s)
{
  guint sel;
  (void) pspec;
  if (s->syncing || s->wallpaper == NULL)
    return;
  sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (obj));
  sel = MIN (sel, (guint) G_N_ELEMENTS (PHOTO_ROTATE_VALUES) - 1);
  ha_wallpaper_set_photo_rotate_s (s->wallpaper, PHOTO_ROTATE_VALUES[sel]);
  ha_wallpaper_save_prefs (s->wallpaper);
}

static void
on_night_audio_clicked (GtkButton *btn, HaSettingsView *s)
{
  (void) btn;
  post_endpoint (s, "/api/v1/voice/audio/night/toggle");
}

static void
on_sleep_clicked (GtkButton *btn, HaSettingsView *s)
{
  (void) btn;
  if (s->dbus_compat != NULL)
    ha_dbus_compat_lock (s->dbus_compat);
  post_endpoint (s, "/api/v1/display/off");
}

static void
on_preview_standby_clicked (GtkButton *btn, HaSettingsView *s)
{
  (void) btn;
  if (s->on_preview_standby != NULL)
    s->on_preview_standby (s->user_data);
}

static void
on_mute_clicked (GtkButton *btn, HaSettingsView *s)
{
  (void) btn;
  post_endpoint (s, "/api/v1/voice/audio/mute/toggle");
}

static void
on_vol_down_clicked (GtkButton *btn, HaSettingsView *s)
{
  (void) btn;
  post_endpoint (s, "/api/v1/voice/audio/volume/down");
}

static void
on_vol_up_clicked (GtkButton *btn, HaSettingsView *s)
{
  (void) btn;
  post_endpoint (s, "/api/v1/voice/audio/volume/up");
}

static void
on_open_voice_clicked (GtkButton *btn, HaSettingsView *s)
{
  (void) btn;
  if (s->on_open_voice != NULL)
    s->on_open_voice (s->user_data);
}

static void
on_open_apps_clicked (GtkButton *btn, HaSettingsView *s)
{
  (void) btn;
  if (s->on_open_apps != NULL)
    s->on_open_apps (s->user_data);
}

static void
on_preset_clicked (GtkButton *btn, HaSettingsView *s)
{
  const char *pid = g_object_get_data (G_OBJECT (btn), "ha-preset-id");
  if (s->wallpaper == NULL || pid == NULL)
    return;
  ha_wallpaper_set_preset_id (s->wallpaper, pid);
  ha_wallpaper_save_prefs (s->wallpaper);
}

static void
on_color_slider_changed (GtkRange *range, HaSettingsView *s)
{
  (void) range;
  if (s->syncing || s->wallpaper == NULL)
    return;
  ha_wallpaper_set_custom_color (s->wallpaper,
                                 (int) gtk_range_get_value (GTK_RANGE (s->hue_scale)),
                                 (int) gtk_range_get_value (GTK_RANGE (s->light_scale)));
  ha_wallpaper_save_prefs (s->wallpaper);
}

static void
on_photo_pick_clicked (GtkButton *btn, HaSettingsView *s)
{
  const char *path = g_object_get_data (G_OBJECT (btn), "ha-photo-path");
  if (s->wallpaper != NULL && path != NULL && ha_wallpaper_set_photo_path (s->wallpaper, path))
    ha_wallpaper_save_prefs (s->wallpaper);
}

static void
refresh_photos_list (HaSettingsView *s)
{
  g_autoptr (GPtrArray) photos = ha_wallpaper_scan_photos ();
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (s->photos_flow)) != NULL)
    gtk_flow_box_remove (GTK_FLOW_BOX (s->photos_flow), child);

  if (photos->len == 0) {
    GtkWidget *lbl = gtk_label_new (zh ? "未在 ~/Pictures/HomeView 找到本地图片" : "No local images in ~/Pictures/HomeView");
    gtk_widget_add_css_class (lbl, "bento-card-meta");
    gtk_flow_box_append (GTK_FLOW_BOX (s->photos_flow), lbl);
    return;
  }

  for (guint i = 0; i < photos->len && i < 12; i++) {
    const char *p = g_ptr_array_index (photos, i);
    g_autofree char *name = g_path_get_basename (p);
    GtkWidget *btn = gtk_button_new_with_label (name);
    gtk_widget_add_css_class (btn, "ha-pill-button");
    g_object_set_data_full (G_OBJECT (btn), "ha-photo-path", g_strdup (p), g_free);
    g_signal_connect (btn, "clicked", G_CALLBACK (on_photo_pick_clicked), s);
    gtk_flow_box_append (GTK_FLOW_BOX (s->photos_flow), btn);
  }
}

static void
on_rescan_photos_clicked (GtkButton *btn, HaSettingsView *s)
{
  (void) btn;
  refresh_photos_list (s);
}

static void
on_next_photo_clicked (GtkButton *btn, HaSettingsView *s)
{
  (void) btn;
  if (s->wallpaper != NULL && ha_wallpaper_next_photo (s->wallpaper))
    ha_wallpaper_save_prefs (s->wallpaper);
}

static void
on_mini_preview_draw (GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer user_data)
{
  HaSettingsView *s = user_data;
  cairo_surface_t *surf;
  int sw, sh;
  (void) area;

  if (s->wallpaper == NULL || w < 10 || h < 10)
    return;
  surf = ha_wallpaper_get_base_surface (s->wallpaper);
  if (surf == NULL)
    return;

  sw = cairo_image_surface_get_width (surf);
  sh = cairo_image_surface_get_height (surf);
  cairo_save (cr);
  ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, w - 1.0, h - 1.0, HA_RADIUS_PREVIEW);
  cairo_clip (cr);

  cairo_save (cr);
  cairo_scale (cr, (double) w / (double) sw, (double) h / (double) sh);
  cairo_set_source_surface (cr, surf, 0, 0);
  cairo_paint (cr);
  cairo_restore (cr);

  /* Mini Bento preview card outlines with concentric 8px smooth corners */
  double cw = (w - 40) / 3.0;
  double tr = 0.08, tg = 0.14, tb = 0.22;
  gboolean night = ha_wallpaper_get_night_glass (s->wallpaper);
  ha_wallpaper_get_tonal_rgb (s->wallpaper, 0.0, 0.22, night ? 0.12 : 0.20, &tr, &tg, &tb);
  for (int i = 0; i < 3; i++) {
    ha_cairo_smooth_rounded_rect (cr, 14 + i * (cw + 6), h * 0.42, cw, h * 0.34, 8.0);
    cairo_set_source_rgba (cr, tr, tg, tb, night ? 0.56 : 0.34);
    cairo_fill_preserve (cr);
    cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.42);
    cairo_set_line_width (cr, 1.0);
    cairo_stroke (cr);
  }
  cairo_restore (cr);

  ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, w - 1.0, h - 1.0, HA_RADIUS_PREVIEW);
  cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.28);
  cairo_set_line_width (cr, 1.0);
  cairo_stroke (cr);
}

static void
on_wp_changed (HaWallpaper *wp, gpointer user_data)
{
  HaSettingsView *s = user_data;
  if (wp != NULL && !s->syncing) {
    s->syncing = TRUE;
    if (s->bento_layout_dropdown != NULL)
      gtk_drop_down_set_selected (s->bento_layout_dropdown, (guint) ha_wallpaper_get_bento_layout (wp));
    if (s->anim_speed_scale != NULL) {
      double spd = ha_wallpaper_get_animation_speed (wp);
      g_autofree char *txt = g_strdup_printf ("%.2f×", spd);
      gtk_range_set_value (GTK_RANGE (s->anim_speed_scale), spd);
      set_settings_metric_label (s->anim_speed_val, txt);
    }
    s->syncing = FALSE;
  }
  if (GTK_IS_WIDGET (s->mini_preview))
    gtk_widget_queue_draw (GTK_WIDGET (s->mini_preview));
}

static GtkWidget *
make_sidebar_row (HaWallpaper *wp, const char *icon_name, const char *title, const char *badge_cls)
{
  GtkWidget *row_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *badge = ha_glass_icon_new (wp,
                                        NULL,
                                        icon_name,
                                        ha_glass_tint_from_class (badge_cls),
                                        28,
                                        15,
                                        HA_RADIUS_ICON_XS);
  GtkWidget *lbl = gtk_label_new (title);

  gtk_widget_add_css_class (row_box, "hv-settings-nav-row");
  gtk_label_set_xalign (GTK_LABEL (lbl), 0.0f);
  gtk_box_append (GTK_BOX (row_box), badge);
  gtk_box_append (GTK_BOX (row_box), lbl);
  return row_box;
}

static GtkWidget *
wrap_scroll_page (GtkWidget *content)
{
  GtkWidget *scroll = gtk_scrolled_window_new ();
  gtk_widget_set_margin_start (content, 8);
  gtk_widget_set_margin_end (content, 8);
  gtk_widget_set_margin_top (content, 4);
  gtk_widget_set_margin_bottom (content, 8);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), content);
  return scroll;
}

HaSettingsView *
ha_settings_view_new (HaWallpaper          *wallpaper,
                      HaDbusCompat         *dbus_compat,
                      HaSettingsActionFunc  on_close,
                      HaSettingsActionFunc  on_preview_standby,
                      HaSettingsActionFunc  on_open_voice,
                      HaSettingsActionFunc  on_open_apps,
                      gpointer              user_data)
{
  HaSettingsView *s = g_new0 (HaSettingsView, 1);
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *hdr, *back_btn, *title_lbl, *body, *side_box;

  s->wallpaper = wallpaper;
  s->dbus_compat = dbus_compat;
  s->cancellable = g_cancellable_new ();
  s->on_close = on_close;
  s->on_preview_standby = on_preview_standby;
  s->on_open_voice = on_open_voice;
  s->on_open_apps = on_open_apps;
  s->user_data = user_data;

  s->root = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
  gtk_widget_set_size_request (s->root, 900, 560);

  hdr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  back_btn = gtk_button_new_with_label (zh ? "‹ 返回桌面" : "‹ Back");
  gtk_widget_add_css_class (back_btn, "ha-pill-button");
  g_signal_connect (back_btn, "clicked", G_CALLBACK (on_close_btn_clicked), s);
  title_lbl = gtk_label_new (zh ? "设置" : "Settings");
  gtk_widget_add_css_class (title_lbl, "ha-overlay-title");
  gtk_widget_set_hexpand (title_lbl, TRUE);
  gtk_label_set_xalign (GTK_LABEL (title_lbl), 0.0f);
  gtk_box_append (GTK_BOX (hdr), back_btn);
  gtk_box_append (GTK_BOX (hdr), title_lbl);

  body = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
  gtk_widget_set_vexpand (body, TRUE);

  side_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_size_request (side_box, 210, -1);
  s->sidebar = GTK_LIST_BOX (gtk_list_box_new ());
  gtk_widget_add_css_class (GTK_WIDGET (s->sidebar), "navigation-sidebar");
  gtk_list_box_append (s->sidebar, make_sidebar_row (wallpaper, "emblem-system-symbolic", zh ? "通用" : "General", "badge-blue"));
  gtk_list_box_append (s->sidebar, make_sidebar_row (wallpaper, "display-brightness-symbolic", zh ? "显示与待机" : "Display & Standby", "badge-teal"));
  gtk_list_box_append (s->sidebar, make_sidebar_row (wallpaper, "image-x-generic-symbolic", zh ? "壁纸与外观" : "Wallpaper", "badge-indigo"));
  gtk_list_box_append (s->sidebar, make_sidebar_row (wallpaper, "user-home-symbolic", zh ? "家庭与语音" : "HA & Voice", "badge-amber"));
  gtk_list_box_append (s->sidebar, make_sidebar_row (wallpaper, "dialog-information-symbolic", zh ? "系统与关于" : "System & About", "badge-slate"));
  g_signal_connect (s->sidebar, "row-selected", G_CALLBACK (on_sidebar_row_selected), s);
  gtk_box_append (GTK_BOX (side_box), GTK_WIDGET (s->sidebar));

  s->content_stack = GTK_STACK (gtk_stack_new ());
  gtk_widget_set_hexpand (GTK_WIDGET (s->content_stack), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (s->content_stack), TRUE);

  /* Page 1: General */
  {
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 16);
    GtkWidget *grp = adw_preferences_group_new ();
    adw_preferences_group_set_title (ADW_PREFERENCES_GROUP (grp), zh ? "桌面环境" : "Shell Session");

    GtkWidget *r_sess = adw_action_row_new ();
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (r_sess), "HA Shell");
    adw_action_row_set_subtitle (ADW_ACTION_ROW (r_sess), "GTK4 + gtk4-layer-shell on phoc (google-kukui · 1280×800)");
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), r_sess);

    GtkWidget *r_refresh = adw_action_row_new ();
    GtkWidget *btn_ref = gtk_button_new_with_label (zh ? "立即刷新" : "Refresh");
    gtk_widget_set_valign (btn_ref, GTK_ALIGN_CENTER);
    g_signal_connect (btn_ref, "clicked", G_CALLBACK (on_refresh_ha_clicked), s);
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (r_refresh), zh ? "刷新 Home Assistant 状态" : "Refresh HA State");
    adw_action_row_add_suffix (ADW_ACTION_ROW (r_refresh), btn_ref);
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), r_refresh);

    GtkWidget *r_phosh = adw_action_row_new ();
    GtkWidget *btn_phosh = gtk_button_new_with_label (zh ? "切换回 Phosh" : "Switch to Phosh");
    gtk_widget_set_valign (btn_phosh, GTK_ALIGN_CENTER);
    g_signal_connect (btn_phosh, "clicked", G_CALLBACK (on_switch_phosh_clicked), s);
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (r_phosh), zh ? "恢复原生 Phosh 桌面" : "Revert to Stock Phosh");
    adw_action_row_set_subtitle (ADW_ACTION_ROW (r_phosh), "/home/user/backups/switch-back-to-phosh.sh");
    adw_action_row_add_suffix (ADW_ACTION_ROW (r_phosh), btn_phosh);
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), r_phosh);

    gtk_box_append (GTK_BOX (box), grp);
    gtk_stack_add_named (s->content_stack, wrap_scroll_page (box), "general");
  }

  /* Page 2: Display & Standby */
  {
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 16);
    GtkWidget *grp = adw_preferences_group_new ();
    adw_preferences_group_set_title (ADW_PREFERENCES_GROUP (grp), zh ? "屏幕与待机" : "Display & Standby");

    GtkWidget *r_bright = adw_action_row_new ();
    GtkWidget *b_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
    s->bright_scale = GTK_SCALE (gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 1, 100, 1));
    gtk_widget_set_size_request (GTK_WIDGET (s->bright_scale), 200, -1);
    gtk_widget_add_css_class (GTK_WIDGET (s->bright_scale), "hv-cc-slider");
    s->bright_val = GTK_LABEL (gtk_label_new ("75%"));
    gtk_widget_add_css_class (GTK_WIDGET (s->bright_val), "hv-cc-bright-val");
    set_settings_metric_label (s->bright_val, "75%");
    g_signal_connect (s->bright_scale, "value-changed", G_CALLBACK (on_bright_changed), s);
    gtk_box_append (GTK_BOX (b_box), GTK_WIDGET (s->bright_scale));
    gtk_box_append (GTK_BOX (b_box), GTK_WIDGET (s->bright_val));
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (r_bright), zh ? "屏幕亮度" : "Brightness");
    adw_action_row_add_suffix (ADW_ACTION_ROW (r_bright), b_box);
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), r_bright);

    s->night_glass_row = ADW_SWITCH_ROW (adw_switch_row_new ());
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (s->night_glass_row), zh ? "夜间深色玻璃" : "Night Frosted Glass");
    adw_action_row_set_subtitle (ADW_ACTION_ROW (s->night_glass_row), zh ? "压暗桌面卡片毛玻璃底色" : "Use darker smoked glass tint");
    g_signal_connect (s->night_glass_row, "notify::active", G_CALLBACK (on_night_glass_toggled), s);
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), GTK_WIDGET (s->night_glass_row));

    s->bedside_dim_row = ADW_SWITCH_ROW (adw_switch_row_new ());
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (s->bedside_dim_row), zh ? "夜间床头自动护眼 (22:00–07:00)" : "Bedside Night Dimming (22:00–07:00)");
    adw_action_row_set_subtitle (ADW_ACTION_ROW (s->bedside_dim_row), zh ? "待机时自动降低背光并切换暖红护眼表盘" : "Auto-dim backlight & warm amber-red StandBy at night");
    g_signal_connect (s->bedside_dim_row, "notify::active", G_CALLBACK (on_bedside_dim_toggled), s);
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), GTK_WIDGET (s->bedside_dim_row));

    s->high_contrast_row = ADW_SWITCH_ROW (adw_switch_row_new ());
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (s->high_contrast_row), zh ? "关怀高对比模式" : "High-Contrast Care Mode");
    adw_action_row_set_subtitle (ADW_ACTION_ROW (s->high_contrast_row), zh ? "增强大字 Bento 卡片底色对比度，更易阅读" : "Higher opacity frosted cards for easier reading");
    g_signal_connect (s->high_contrast_row, "notify::active", G_CALLBACK (on_high_contrast_toggled), s);
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), GTK_WIDGET (s->high_contrast_row));

    s->reduced_motion_row = ADW_SWITCH_ROW (adw_switch_row_new ());
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (s->reduced_motion_row), zh ? "减少动态效果" : "Reduced Motion");
    adw_action_row_set_subtitle (ADW_ACTION_ROW (s->reduced_motion_row), zh ? "接近唤醒与待机切换改用简洁柔和淡入淡出" : "Use minimal opacity cross-fades for presence transitions");
    g_signal_connect (s->reduced_motion_row, "notify::active", G_CALLBACK (on_reduced_motion_toggled), s);
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), GTK_WIDGET (s->reduced_motion_row));

    {
      GtkWidget *r_speed = adw_action_row_new ();
      GtkWidget *spd_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
      s->anim_speed_scale = GTK_SCALE (gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 0.25, 2.50, 0.05));
      gtk_widget_set_size_request (GTK_WIDGET (s->anim_speed_scale), 200, -1);
      gtk_widget_add_css_class (GTK_WIDGET (s->anim_speed_scale), "hv-cc-slider");
      gtk_scale_add_mark (s->anim_speed_scale, 0.50, GTK_POS_BOTTOM, NULL);
      gtk_scale_add_mark (s->anim_speed_scale, 1.00, GTK_POS_BOTTOM, NULL);
      gtk_scale_add_mark (s->anim_speed_scale, 1.50, GTK_POS_BOTTOM, NULL);
      gtk_scale_add_mark (s->anim_speed_scale, 2.00, GTK_POS_BOTTOM, NULL);
      s->anim_speed_val = GTK_LABEL (gtk_label_new ("1.00×"));
      gtk_widget_add_css_class (GTK_WIDGET (s->anim_speed_val), "hv-cc-bright-val");
      set_settings_metric_label (s->anim_speed_val, "1.00×");
      g_signal_connect (s->anim_speed_scale, "value-changed", G_CALLBACK (on_anim_speed_changed), s);
      gtk_box_append (GTK_BOX (spd_box), GTK_WIDGET (s->anim_speed_scale));
      gtk_box_append (GTK_BOX (spd_box), GTK_WIDGET (s->anim_speed_val));
      adw_preferences_row_set_title (ADW_PREFERENCES_ROW (r_speed), zh ? "动画速度" : "Animation Speed");
      adw_action_row_set_subtitle (ADW_ACTION_ROW (r_speed),
                                   zh ? "调节语音界面、卡片切换与待机动画速度 (0.25×–2.50×)"
                                      : "Adjust speed for voice UI, card transitions, and standby motion (0.25×–2.50×)");
      adw_action_row_add_suffix (ADW_ACTION_ROW (r_speed), spd_box);
      adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), r_speed);
    }

    const char *bento_styles[] = {
      zh ? "居家模块 (默认)" : "Home Modular",
      zh ? "明亮九宫格" : "Home Grid",
      zh ? "光影时钟相册" : "Photo Clock",
      zh ? "极简无边框" : "Borderless Modular",
      zh ? "立体光影时钟" : "Fade Clock",
      zh ? "月历日程" : "Calendar",
      NULL,
    };
    GtkWidget *r_bento = adw_action_row_new ();
    s->bento_layout_dropdown = GTK_DROP_DOWN (gtk_drop_down_new_from_strings (bento_styles));
    gtk_widget_set_valign (GTK_WIDGET (s->bento_layout_dropdown), GTK_ALIGN_CENTER);
    g_signal_connect (s->bento_layout_dropdown, "notify::selected", G_CALLBACK (on_bento_layout_changed), s);
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (r_bento), zh ? "桌面 Bento 布局" : "Bento Grid Layout");
    adw_action_row_add_suffix (ADW_ACTION_ROW (r_bento), GTK_WIDGET (s->bento_layout_dropdown));
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), r_bento);

    const char *styles[] = {
      zh ? "极简时钟" : "Minimal",
      zh ? "大字排版" : "Editorial",
      zh ? "照片画框" : "Photo Frame",
      zh ? "立体指针" : "Fade Analog",
      zh ? "双行巨字" : "Stacked Digital",
      NULL,
    };
    GtkWidget *r_style = adw_action_row_new ();
    s->standby_dropdown = GTK_DROP_DOWN (gtk_drop_down_new_from_strings (styles));
    gtk_widget_set_valign (GTK_WIDGET (s->standby_dropdown), GTK_ALIGN_CENTER);
    g_signal_connect (s->standby_dropdown, "notify::selected", G_CALLBACK (on_standby_style_changed), s);
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (r_style), zh ? "待机表盘样式" : "Standby Clock Style");
    adw_action_row_add_suffix (ADW_ACTION_ROW (r_style), GTK_WIDGET (s->standby_dropdown));
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), r_style);

    const char *timeouts[] = { zh ? "永不" : "Off", zh ? "1 分钟" : "1 min", zh ? "2 分钟" : "2 min", zh ? "5 分钟" : "5 min", zh ? "10 分钟" : "10 min", NULL };
    GtkWidget *r_timeout = adw_action_row_new ();
    s->standby_timeout_dropdown = GTK_DROP_DOWN (gtk_drop_down_new_from_strings (timeouts));
    gtk_widget_set_valign (GTK_WIDGET (s->standby_timeout_dropdown), GTK_ALIGN_CENTER);
    g_signal_connect (s->standby_timeout_dropdown, "notify::selected", G_CALLBACK (on_standby_timeout_changed), s);
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (r_timeout), zh ? "无操作自动待机" : "Auto-Standby Timeout");
    adw_action_row_add_suffix (ADW_ACTION_ROW (r_timeout), GTK_WIDGET (s->standby_timeout_dropdown));
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), r_timeout);

    GtkWidget *btn_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *btn_sb = gtk_button_new_with_label (zh ? "预览待机表盘" : "Preview Standby");
    GtkWidget *btn_sl = gtk_button_new_with_label (zh ? "立即息屏" : "Sleep Display");
    GtkWidget *btn_na = gtk_button_new_with_label (zh ? "切换夜间音量" : "Night Audio");
    gtk_widget_add_css_class (btn_sb, "ha-pill-button");
    gtk_widget_add_css_class (btn_sl, "ha-pill-button");
    gtk_widget_add_css_class (btn_na, "ha-pill-button");
    g_signal_connect (btn_sb, "clicked", G_CALLBACK (on_preview_standby_clicked), s);
    g_signal_connect (btn_sl, "clicked", G_CALLBACK (on_sleep_clicked), s);
    g_signal_connect (btn_na, "clicked", G_CALLBACK (on_night_audio_clicked), s);
    gtk_box_append (GTK_BOX (btn_row), btn_sb);
    gtk_box_append (GTK_BOX (btn_row), btn_sl);
    gtk_box_append (GTK_BOX (btn_row), btn_na);

    gtk_box_append (GTK_BOX (box), grp);
    gtk_box_append (GTK_BOX (box), btn_row);
    gtk_stack_add_named (s->content_stack, wrap_scroll_page (box), "display");
  }

  /* Page 3: Wallpaper & Appearance */
  {
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget *presets_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    const char *ids[] = { "dunes", "alpine", "midnight", "forest" };
    const char *names[] = { zh ? "香槟丝绸" : "Champagne", zh ? "钴蓝光影" : "Cobalt", zh ? "琥珀暖金" : "Amber", zh ? "翡翠琉璃" : "Emerald" };

    s->mini_preview = GTK_DRAWING_AREA (gtk_drawing_area_new ());
    gtk_widget_set_size_request (GTK_WIDGET (s->mini_preview), 360, 150);
    gtk_drawing_area_set_draw_func (s->mini_preview, on_mini_preview_draw, s, NULL);
    gtk_box_append (GTK_BOX (box), GTK_WIDGET (s->mini_preview));

    for (int i = 0; i < 4; i++) {
      GtkWidget *b = gtk_button_new_with_label (names[i]);
      gtk_widget_add_css_class (b, "ha-pill-button");
      g_object_set_data (G_OBJECT (b), "ha-preset-id", (gpointer) ids[i]);
      g_signal_connect (b, "clicked", G_CALLBACK (on_preset_clicked), s);
      gtk_box_append (GTK_BOX (presets_row), b);
    }
    gtk_box_append (GTK_BOX (box), presets_row);

    GtkWidget *hue_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    s->hue_scale = GTK_SCALE (gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 0, 360, 1));
    gtk_widget_set_hexpand (GTK_WIDGET (s->hue_scale), TRUE);
    s->light_scale = GTK_SCALE (gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 15, 85, 1));
    gtk_widget_set_hexpand (GTK_WIDGET (s->light_scale), TRUE);
    g_signal_connect (s->hue_scale, "value-changed", G_CALLBACK (on_color_slider_changed), s);
    g_signal_connect (s->light_scale, "value-changed", G_CALLBACK (on_color_slider_changed), s);
    gtk_box_append (GTK_BOX (hue_row), gtk_label_new (zh ? "自定义色调" : "Hue"));
    gtk_box_append (GTK_BOX (hue_row), GTK_WIDGET (s->hue_scale));
    gtk_box_append (GTK_BOX (hue_row), gtk_label_new (zh ? "明暗" : "Light"));
    gtk_box_append (GTK_BOX (hue_row), GTK_WIDGET (s->light_scale));
    gtk_box_append (GTK_BOX (box), hue_row);

    GtkWidget *ph_hdr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *rescan = gtk_button_new_with_label (zh ? "扫描本地相册" : "Rescan Photos");
    GtkWidget *next_btn = gtk_button_new_with_label (zh ? "下一张" : "Next Photo");
    const char *rotates[] = { zh ? "关闭轮换" : "Off", zh ? "每 1 分钟" : "1 min", zh ? "每 5 分钟" : "5 min", zh ? "每 15 分钟" : "15 min", NULL };
    GtkWidget *rot_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *rot_lbl = gtk_label_new (zh ? "相册自动轮换" : "Photo Rotation");
    gtk_widget_add_css_class (rescan, "ha-pill-button");
    gtk_widget_add_css_class (next_btn, "ha-pill-button");
    g_signal_connect (rescan, "clicked", G_CALLBACK (on_rescan_photos_clicked), s);
    g_signal_connect (next_btn, "clicked", G_CALLBACK (on_next_photo_clicked), s);
    gtk_box_append (GTK_BOX (ph_hdr), gtk_label_new ("~/Pictures/HomeView"));
    gtk_box_append (GTK_BOX (ph_hdr), rescan);
    gtk_box_append (GTK_BOX (ph_hdr), next_btn);
    gtk_box_append (GTK_BOX (box), ph_hdr);

    gtk_widget_set_hexpand (rot_lbl, TRUE);
    gtk_label_set_xalign (GTK_LABEL (rot_lbl), 0.0f);
    s->photo_rotate_dropdown = GTK_DROP_DOWN (gtk_drop_down_new_from_strings (rotates));
    g_signal_connect (s->photo_rotate_dropdown, "notify::selected", G_CALLBACK (on_photo_rotate_changed), s);
    gtk_box_append (GTK_BOX (rot_row), rot_lbl);
    gtk_box_append (GTK_BOX (rot_row), GTK_WIDGET (s->photo_rotate_dropdown));
    gtk_box_append (GTK_BOX (box), rot_row);

    s->photos_flow = gtk_flow_box_new ();
    gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (s->photos_flow), GTK_SELECTION_NONE);
    gtk_box_append (GTK_BOX (box), s->photos_flow);
    refresh_photos_list (s);

    gtk_stack_add_named (s->content_stack, wrap_scroll_page (box), "wallpaper");
  }

  /* Page 4: HA & Voice */
  {
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
    GtkWidget *grp = adw_preferences_group_new ();
    adw_preferences_group_set_title (ADW_PREFERENCES_GROUP (grp), zh ? "服务健康状态" : "Service Health");
    s->row_docker = ADW_ACTION_ROW (adw_action_row_new ());
    s->row_ha = ADW_ACTION_ROW (adw_action_row_new ());
    s->row_voice = ADW_ACTION_ROW (adw_action_row_new ());
    s->row_env = ADW_ACTION_ROW (adw_action_row_new ());
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (s->row_docker), "Docker");
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (s->row_ha), "Home Assistant");
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (s->row_voice), "Wyoming Voice");
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (s->row_env), zh ? "环境感知" : "Environment");
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), GTK_WIDGET (s->row_docker));
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), GTK_WIDGET (s->row_ha));
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), GTK_WIDGET (s->row_voice));
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), GTK_WIDGET (s->row_env));

    GtkWidget *arow = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *bmute = gtk_button_new_with_label (zh ? "静音/取消" : "Mute");
    GtkWidget *bvd = gtk_button_new_with_label (zh ? "音量 -" : "Vol -");
    GtkWidget *bvu = gtk_button_new_with_label (zh ? "音量 +" : "Vol +");
    GtkWidget *bvo = gtk_button_new_with_label (zh ? "语音波形" : "Voice View");
    gtk_widget_add_css_class (bmute, "ha-pill-button");
    gtk_widget_add_css_class (bvd, "ha-pill-button");
    gtk_widget_add_css_class (bvu, "ha-pill-button");
    gtk_widget_add_css_class (bvo, "ha-pill-button");
    g_signal_connect (bmute, "clicked", G_CALLBACK (on_mute_clicked), s);
    g_signal_connect (bvd, "clicked", G_CALLBACK (on_vol_down_clicked), s);
    g_signal_connect (bvu, "clicked", G_CALLBACK (on_vol_up_clicked), s);
    g_signal_connect (bvo, "clicked", G_CALLBACK (on_open_voice_clicked), s);
    gtk_box_append (GTK_BOX (arow), bmute);
    gtk_box_append (GTK_BOX (arow), bvd);
    gtk_box_append (GTK_BOX (arow), bvu);
    gtk_box_append (GTK_BOX (arow), bvo);

    gtk_box_append (GTK_BOX (box), grp);
    gtk_box_append (GTK_BOX (box), arow);
    gtk_stack_add_named (s->content_stack, wrap_scroll_page (box), "ha");
  }

  /* Page 5: System & About */
  {
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
    GtkWidget *grp = adw_preferences_group_new ();
    adw_preferences_group_set_title (ADW_PREFERENCES_GROUP (grp), zh ? "系统与关于" : "System & About");

    GtkWidget *r_ver = adw_action_row_new ();
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (r_ver), "ha-shell 0.4.0");
    adw_action_row_set_subtitle (ADW_ACTION_ROW (r_ver), "Inspired by x08A-HomeView-Pro8 · Native GTK4 + libadwaita + gtk4-layer-shell");
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), r_ver);

    GtkWidget *r_apps = adw_action_row_new ();
    GtkWidget *bapps = gtk_button_new_with_label (zh ? "打开应用启动器" : "Open Apps");
    gtk_widget_set_valign (bapps, GTK_ALIGN_CENTER);
    g_signal_connect (bapps, "clicked", G_CALLBACK (on_open_apps_clicked), s);
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (r_apps), zh ? "Wayland 应用" : "Installed Applications");
    adw_action_row_add_suffix (ADW_ACTION_ROW (r_apps), bapps);
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), r_apps);

    s->perf_hud_row = ADW_SWITCH_ROW (adw_switch_row_new ());
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (s->perf_hud_row),
                                   zh ? "性能监控 HUD (FPS / 帧耗时)" : "Performance HUD (FPS & Frame Time)");
    adw_action_row_set_subtitle (ADW_ACTION_ROW (s->perf_hud_row),
                                 zh ? "实时显示 GSK GPU 渲染器与帧率指标" : "Show live GSK GPU renderer and frame timing pill");
    g_signal_connect (s->perf_hud_row, "notify::active", G_CALLBACK (on_perf_hud_changed), s);
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (grp), GTK_WIDGET (s->perf_hud_row));

    gtk_box_append (GTK_BOX (box), grp);
    gtk_stack_add_named (s->content_stack, wrap_scroll_page (box), "about");
  }

  if (s->wallpaper != NULL) {
    s->syncing = TRUE;
    adw_switch_row_set_active (s->night_glass_row, ha_wallpaper_get_night_glass (s->wallpaper));
    adw_switch_row_set_active (s->bedside_dim_row, ha_wallpaper_get_bedside_night_dim (s->wallpaper));
    adw_switch_row_set_active (s->high_contrast_row, ha_wallpaper_get_high_contrast_care (s->wallpaper));
    adw_switch_row_set_active (s->reduced_motion_row, ha_wallpaper_get_reduced_motion (s->wallpaper));
    if (s->anim_speed_scale != NULL) {
      double spd = ha_wallpaper_get_animation_speed (s->wallpaper);
      g_autofree char *txt = g_strdup_printf ("%.2f×", spd);
      gtk_range_set_value (GTK_RANGE (s->anim_speed_scale), spd);
      set_settings_metric_label (s->anim_speed_val, txt);
    }
    gtk_drop_down_set_selected (s->bento_layout_dropdown, (guint) ha_wallpaper_get_bento_layout (s->wallpaper));
    gtk_drop_down_set_selected (s->standby_dropdown, (guint) ha_wallpaper_get_standby_style (s->wallpaper));
    gtk_drop_down_set_selected (s->standby_timeout_dropdown,
                                find_int_option (STANDBY_TIMEOUT_VALUES,
                                                 G_N_ELEMENTS (STANDBY_TIMEOUT_VALUES),
                                                 ha_wallpaper_get_standby_timeout_s (s->wallpaper),
                                                 3));
    gtk_drop_down_set_selected (s->photo_rotate_dropdown,
                                find_int_option (PHOTO_ROTATE_VALUES,
                                                 G_N_ELEMENTS (PHOTO_ROTATE_VALUES),
                                                 ha_wallpaper_get_photo_rotate_s (s->wallpaper),
                                                 2));
    gtk_range_set_value (GTK_RANGE (s->hue_scale), ha_wallpaper_get_hue (s->wallpaper));
    gtk_range_set_value (GTK_RANGE (s->light_scale), ha_wallpaper_get_lightness (s->wallpaper));
    s->syncing = FALSE;
    s->wp_listener_id = ha_wallpaper_add_listener (s->wallpaper, on_wp_changed, s);
  }
  ha_settings_view_sync_brightness (s, s->dbus_compat != NULL ? ha_dbus_compat_get_brightness (s->dbus_compat) : 75);

  gtk_box_append (GTK_BOX (body), side_box);
  gtk_box_append (GTK_BOX (body), GTK_WIDGET (s->content_stack));
  gtk_box_append (GTK_BOX (s->root), hdr);
  gtk_box_append (GTK_BOX (s->root), body);

  gtk_list_box_select_row (s->sidebar, gtk_list_box_get_row_at_index (s->sidebar, 0));
  return s;
}

void
ha_settings_view_free (HaSettingsView *s)
{
  if (s == NULL)
    return;
  if (s->wallpaper != NULL && s->wp_listener_id != 0)
    ha_wallpaper_remove_listener (s->wallpaper, s->wp_listener_id);
  if (s->cancellable != NULL)
    g_cancellable_cancel (s->cancellable);
  g_clear_object (&s->cancellable);
  g_free (s);
}

GtkWidget *ha_settings_view_get_widget (HaSettingsView *s) { return s->root; }

void
ha_settings_view_select_page (HaSettingsView *s, const char *page_name)
{
  if (s == NULL || page_name == NULL)
    return;
  for (guint i = 0; i < G_N_ELEMENTS (PAGE_NAMES); i++) {
    if (g_strcmp0 (PAGE_NAMES[i], page_name) == 0) {
      gtk_list_box_select_row (s->sidebar, gtk_list_box_get_row_at_index (s->sidebar, (int) i));
      gtk_stack_set_visible_child_name (s->content_stack, PAGE_NAMES[i]);
      return;
    }
  }
}

void
ha_settings_view_sync_brightness (HaSettingsView *s, int brightness)
{
  g_autofree char *txt = NULL;
  if (s == NULL || s->bright_scale == NULL)
    return;
  s->syncing = TRUE;
  gtk_range_set_value (GTK_RANGE (s->bright_scale), CLAMP (brightness, 0, 100));
  txt = g_strdup_printf ("%d%%", CLAMP (brightness, 0, 100));
  set_settings_metric_label (s->bright_val, txt);
  s->syncing = FALSE;
}

void
ha_settings_view_update_status (HaSettingsView *s, const HaStatusModel *model)
{
  if (s == NULL || model == NULL)
    return;
  if (model->docker.summary)
    adw_action_row_set_subtitle (s->row_docker, model->docker.summary);
  if (model->homeassistant.summary)
    adw_action_row_set_subtitle (s->row_ha, model->homeassistant.summary);
  if (model->voice.summary)
    adw_action_row_set_subtitle (s->row_voice, model->voice.summary);
  if (model->environment.summary)
    adw_action_row_set_subtitle (s->row_env, model->environment.summary);
}

void
ha_settings_view_set_perf_callback (HaSettingsView     *s,
                                    HaSettingsBoolFunc  callback,
                                    gpointer            user_data)
{
  if (s == NULL)
    return;
  s->on_perf_hud_toggled = callback;
  s->perf_user_data = user_data;
}

void
ha_settings_view_sync_perf_hud (HaSettingsView *s, gboolean enabled)
{
  if (s == NULL || s->perf_hud_row == NULL)
    return;
  s->syncing = TRUE;
  adw_switch_row_set_active (s->perf_hud_row, !!enabled);
  s->syncing = FALSE;
}
