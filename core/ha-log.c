#include "ha-log.h"

#include <json-glib/json-glib.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HA_LOG_DEDUP_SLOTS     64
#define HA_LOG_DEDUP_WINDOW_US (10 * G_USEC_PER_SEC)

typedef struct {
  guint64        hash;
  GLogLevelFlags level;
  gint64         last_emit_us;
  guint          suppressed;
  gboolean       used;
} HaLogDedupSlot;

static GMutex         g_log_lock;
static char          *g_service_name = NULL;
static gboolean       g_use_syslog_prefix = FALSE;
static gboolean       g_debug_enabled = FALSE;
static int            g_min_rank = 2; /* 0=crit/err, 1=warn, 2=info/msg, 3=debug */
static gboolean       g_writer_installed = FALSE;
static HaLogDedupSlot g_dedup_slots[HA_LOG_DEDUP_SLOTS];
static guint          g_dedup_cursor = 0;

static int
level_to_rank (GLogLevelFlags level)
{
  if ((level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL)) != 0)
    return 0;
  if ((level & G_LOG_LEVEL_WARNING) != 0)
    return 1;
  if ((level & (G_LOG_LEVEL_MESSAGE | G_LOG_LEVEL_INFO)) != 0)
    return 2;
  return 3;
}

static int
level_to_syslog_prio (GLogLevelFlags level)
{
  if ((level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL)) != 0)
    return 3; /* LOG_ERR */
  if ((level & G_LOG_LEVEL_WARNING) != 0)
    return 4; /* LOG_WARNING */
  if ((level & (G_LOG_LEVEL_MESSAGE | G_LOG_LEVEL_INFO)) != 0)
    return 6; /* LOG_INFO */
  return 7;   /* LOG_DEBUG */
}

static const char *
level_to_name (GLogLevelFlags level)
{
  if ((level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL)) != 0)
    return "ERROR";
  if ((level & G_LOG_LEVEL_WARNING) != 0)
    return "WARNING";
  if ((level & (G_LOG_LEVEL_MESSAGE | G_LOG_LEVEL_INFO)) != 0)
    return "INFO";
  return "DEBUG";
}

static guint64
fnv1a_update (guint64 h, const char *s)
{
  const unsigned char *p = (const unsigned char *) (s != NULL ? s : "");
  while (*p != '\0') {
    h ^= (guint64) (*p++);
    h *= 1099511628211ULL;
  }
  h ^= 0xffULL;
  h *= 1099511628211ULL;
  return h;
}

static guint64
compute_dedup_hash (const char *domain, GLogLevelFlags level, const char *message)
{
  guint64 h = 14695981039346656037ULL;
  h = fnv1a_update (h, domain);
  h = fnv1a_update (h, message);
  h ^= (guint64) level;
  h *= 1099511628211ULL;
  return h;
}

static void
emit_formatted_line (GLogLevelFlags level,
                     const char    *domain,
                     const char    *event,
                     const char    *corr_id,
                     const char    *message)
{
  guint suppressed = 0;
  gint64 now_us = g_get_monotonic_time ();
  const char *svc;
  gboolean prefix;
  g_autofree char *line = NULL;

  g_mutex_lock (&g_log_lock);
  if (level_to_rank (level) > g_min_rank) {
    g_mutex_unlock (&g_log_lock);
    return;
  }
  svc = g_service_name != NULL ? g_service_name : "ha-shell";
  prefix = g_use_syslog_prefix;
  g_mutex_unlock (&g_log_lock);

  if (!ha_log_dedup_check (domain, level, message, now_us, &suppressed))
    return;

  line = ha_log_format_json (svc, level, domain, event, corr_id, message, suppressed, prefix);
  if (line != NULL) {
    fputs (line, stderr);
    fputc ('\n', stderr);
    fflush (stderr);
  }
}

static GLogWriterOutput
ha_log_glib_writer (GLogLevelFlags   log_level,
                    const GLogField *fields,
                    gsize            n_fields,
                    gpointer         user_data)
{
  const char *domain = NULL;
  const char *message = NULL;
  const char *event = NULL;
  const char *corr_id = NULL;

  (void) user_data;

  for (gsize i = 0; i < n_fields; i++) {
    if (fields[i].key == NULL || fields[i].value == NULL)
      continue;
    if (g_strcmp0 (fields[i].key, "GLIB_DOMAIN") == 0 && fields[i].length < 0)
      domain = (const char *) fields[i].value;
    else if (g_strcmp0 (fields[i].key, "MESSAGE") == 0 && fields[i].length < 0)
      message = (const char *) fields[i].value;
    else if (g_strcmp0 (fields[i].key, "HA_EVENT") == 0 && fields[i].length < 0)
      event = (const char *) fields[i].value;
    else if (g_strcmp0 (fields[i].key, "HA_CORR_ID") == 0 && fields[i].length < 0)
      corr_id = (const char *) fields[i].value;
  }

  emit_formatted_line (log_level,
                       domain != NULL ? domain : "ha-shell",
                       event != NULL ? event : "log",
                       corr_id,
                       message != NULL ? message : "");
  return G_LOG_WRITER_HANDLED;
}

static int
rank_from_name (const char *name)
{
  if (name == NULL || *name == '\0')
    return -1;
  if (g_ascii_strcasecmp (name, "debug") == 0)
    return 3;
  if (g_ascii_strcasecmp (name, "info") == 0 || g_ascii_strcasecmp (name, "message") == 0)
    return 2;
  if (g_ascii_strcasecmp (name, "warning") == 0 || g_ascii_strcasecmp (name, "warn") == 0)
    return 1;
  if (g_ascii_strcasecmp (name, "error") == 0 || g_ascii_strcasecmp (name, "critical") == 0)
    return 0;
  return -1;
}

static const char *
rank_to_name (int rank)
{
  if (rank <= 0)
    return "ERROR";
  if (rank == 1)
    return "WARNING";
  if (rank == 2)
    return "INFO";
  return "DEBUG";
}

void
ha_log_init (const char *service_name)
{
  const char *env_level = g_getenv ("HA_SHELL_LOG_LEVEL");
  const char *journal_stream = g_getenv ("JOURNAL_STREAM");
  const char *force_prefix = g_getenv ("HA_LOG_SYSLOG_PREFIX");
  int parsed_rank;

  g_mutex_lock (&g_log_lock);
  g_free (g_service_name);
  g_service_name = g_strdup (service_name != NULL && service_name[0] != '\0' ? service_name : "ha-shell");
  g_use_syslog_prefix = ((journal_stream != NULL && journal_stream[0] != '\0') ||
                         g_strcmp0 (force_prefix, "1") == 0);

  g_min_rank = 2;
  g_debug_enabled = FALSE;
  parsed_rank = rank_from_name (env_level);
  if (parsed_rank >= 0) {
    g_min_rank = parsed_rank;
    g_debug_enabled = (parsed_rank >= 3);
  }

  if (!g_writer_installed) {
    g_log_set_writer_func (ha_log_glib_writer, NULL, NULL);
    g_writer_installed = TRUE;
  }
  g_mutex_unlock (&g_log_lock);
}

void
ha_log_set_min_level (GLogLevelFlags level)
{
  g_mutex_lock (&g_log_lock);
  g_min_rank = level_to_rank (level);
  g_debug_enabled = (g_min_rank >= 3);
  g_mutex_unlock (&g_log_lock);
}

gboolean
ha_log_set_level_from_name (const char *name)
{
  int rank;

  if (name == NULL || *name == '\0')
    return FALSE;
  if (g_ascii_strcasecmp (name, "toggle") == 0) {
    ha_log_toggle_debug ();
    return TRUE;
  }
  rank = rank_from_name (name);
  if (rank < 0)
    return FALSE;
  g_mutex_lock (&g_log_lock);
  g_min_rank = rank;
  g_debug_enabled = (rank >= 3);
  g_mutex_unlock (&g_log_lock);
  return TRUE;
}

const char *
ha_log_get_level_name (void)
{
  const char *name;
  g_mutex_lock (&g_log_lock);
  name = rank_to_name (g_min_rank);
  g_mutex_unlock (&g_log_lock);
  return name;
}

void
ha_log_toggle_debug (void)
{
  g_mutex_lock (&g_log_lock);
  g_debug_enabled = !g_debug_enabled;
  g_min_rank = g_debug_enabled ? 3 : 2;
  g_mutex_unlock (&g_log_lock);
}

gboolean
ha_log_is_debug_enabled (void)
{
  gboolean enabled;
  g_mutex_lock (&g_log_lock);
  enabled = g_debug_enabled;
  g_mutex_unlock (&g_log_lock);
  return enabled;
}

void
ha_log_event (GLogLevelFlags level,
              const char    *domain,
              const char    *event,
              const char    *corr_id,
              const char    *fmt,
              ...)
{
  va_list args;
  g_autofree char *msg = NULL;

  va_start (args, fmt);
  msg = g_strdup_vprintf (fmt != NULL ? fmt : "", args);
  va_end (args);

  emit_formatted_line (level,
                       domain != NULL ? domain : "ha-shell",
                       event != NULL ? event : "event",
                       corr_id,
                       msg != NULL ? msg : "");
}

char *
ha_log_format_json (const char    *service,
                    GLogLevelFlags level,
                    const char    *domain,
                    const char    *event,
                    const char    *corr_id,
                    const char    *message,
                    guint          suppressed,
                    gboolean       use_syslog_prefix)
{
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (JsonNode) root = NULL;
  g_autoptr (JsonGenerator) gen = NULL;
  g_autofree char *json = NULL;

  json_builder_begin_object (b);
  json_builder_set_member_name (b, "svc");
  json_builder_add_string_value (b, service != NULL ? service : "ha-shell");
  json_builder_set_member_name (b, "lvl");
  json_builder_add_string_value (b, level_to_name (level));
  if (domain != NULL && domain[0] != '\0') {
    json_builder_set_member_name (b, "domain");
    json_builder_add_string_value (b, domain);
  }
  json_builder_set_member_name (b, "event");
  json_builder_add_string_value (b, (event != NULL && event[0] != '\0') ? event : "log");
  json_builder_set_member_name (b, "msg");
  json_builder_add_string_value (b, message != NULL ? message : "");
  if (corr_id != NULL && corr_id[0] != '\0') {
    json_builder_set_member_name (b, "corr_id");
    json_builder_add_string_value (b, corr_id);
  }
  if (suppressed > 0) {
    json_builder_set_member_name (b, "fields");
    json_builder_begin_object (b);
    json_builder_set_member_name (b, "suppressed");
    json_builder_add_int_value (b, (gint64) suppressed);
    json_builder_end_object (b);
  }
  json_builder_end_object (b);

  root = json_builder_get_root (b);
  gen = json_generator_new ();
  json_generator_set_pretty (gen, FALSE);
  json_generator_set_root (gen, root);
  json = json_generator_to_data (gen, NULL);

  if (use_syslog_prefix)
    return g_strdup_printf ("<%d>%s", level_to_syslog_prio (level), json != NULL ? json : "{}");

  {
    g_autoptr (GDateTime) now = g_date_time_new_now_local ();
    g_autofree char *ts = g_date_time_format_iso8601 (now);
    return g_strdup_printf ("%s %s", ts != NULL ? ts : "", json != NULL ? json : "{}");
  }
}

void
ha_log_dedup_reset (void)
{
  g_mutex_lock (&g_log_lock);
  memset (g_dedup_slots, 0, sizeof (g_dedup_slots));
  g_dedup_cursor = 0;
  g_mutex_unlock (&g_log_lock);
}

gboolean
ha_log_dedup_check (const char    *domain,
                    GLogLevelFlags level,
                    const char    *message,
                    gint64         now_us,
                    guint         *suppressed_out)
{
  guint64 h;

  if (suppressed_out != NULL)
    *suppressed_out = 0;

  if ((level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL)) != 0)
    return TRUE;

  h = compute_dedup_hash (domain, level, message);

  g_mutex_lock (&g_log_lock);
  for (guint i = 0; i < HA_LOG_DEDUP_SLOTS; i++) {
    HaLogDedupSlot *s = &g_dedup_slots[i];
    if (!s->used)
      continue;
    if (s->hash == h && s->level == level) {
      if ((now_us - s->last_emit_us) < HA_LOG_DEDUP_WINDOW_US) {
        s->suppressed++;
        g_mutex_unlock (&g_log_lock);
        return FALSE;
      }
      if (suppressed_out != NULL)
        *suppressed_out = s->suppressed;
      s->suppressed = 0;
      s->last_emit_us = now_us;
      g_mutex_unlock (&g_log_lock);
      return TRUE;
    }
  }

  HaLogDedupSlot *slot = &g_dedup_slots[g_dedup_cursor % HA_LOG_DEDUP_SLOTS];
  g_dedup_cursor++;
  slot->used = TRUE;
  slot->hash = h;
  slot->level = level;
  slot->last_emit_us = now_us;
  slot->suppressed = 0;
  g_mutex_unlock (&g_log_lock);
  return TRUE;
}
