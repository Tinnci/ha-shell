#pragma once

#include <glib.h>

G_BEGIN_DECLS

void        ha_log_init              (const char *service_name);
void        ha_log_set_min_level     (GLogLevelFlags level);
gboolean    ha_log_set_level_from_name (const char *name);
const char *ha_log_get_level_name    (void);
void        ha_log_toggle_debug      (void);
gboolean    ha_log_is_debug_enabled  (void);

void     ha_log_event             (GLogLevelFlags level,
                                   const char    *domain,
                                   const char    *event,
                                   const char    *corr_id,
                                   const char    *fmt,
                                   ...) G_GNUC_PRINTF (5, 6);

char    *ha_log_format_json       (const char    *service,
                                   GLogLevelFlags level,
                                   const char    *domain,
                                   const char    *event,
                                   const char    *corr_id,
                                   const char    *message,
                                   guint          suppressed,
                                   gboolean       use_syslog_prefix);

void     ha_log_dedup_reset       (void);
gboolean ha_log_dedup_check       (const char    *domain,
                                   GLogLevelFlags level,
                                   const char    *message,
                                   gint64         now_us,
                                   guint         *suppressed_out);

G_END_DECLS
