#include "ha-i18n.h"

typedef struct {
  const char *key;
  const char *en;
  const char *zh;
} Translation;

static const Translation translations[] = {
  {"voice.stage.listen", "Listen", "聆听"},
  {"voice.stage.stt", "Recognize", "识别"},
  {"voice.stage.think", "Think", "思考"},
  {"voice.stage.speak", "Speak", "播报"},
  {"badge.ok", "OK", "正常"},
  {"badge.warning", "Attention", "注意"},
  {"badge.error", "Fault", "故障"},
  {"fallback.agent_missing", "Agent has not written the status file", "agent 尚未写入状态文件"},
  {"fallback.connecting", "Connecting", "正在连接"},
  {"fallback.environment_detail", "Reading ALS and backlight state", "正在读取 ALS 与背光状态"},
  {"fallback.ha_wait", "Waiting for Home Assistant", "等待 Home Assistant"},
  {"fallback.not_updated", "Not updated yet", "尚未更新"},
  {"fallback.reading", "Reading", "读取"},
  {"fallback.reading_now", "Reading", "正在读取"},
  {"fallback.rest_not_connected", "REST API not connected yet", "REST API 尚未连接"},
  {"fallback.service_disconnected", "Status service disconnected", "状态服务未连接"},
  {"fallback.status_service", "Status service", "状态服务"},
  {"fallback.unavailable", "Status unavailable", "状态不可用"},
  {"fallback.unknown", "unknown", "未知"},
  {"fallback.wait_docker", "Waiting for Docker status", "等待 Docker 状态"},
  {"fallback.wait_environment", "Waiting for environment sensors", "等待环境传感器"},
  {"fallback.wait_voice", "Waiting for voice services", "等待语音服务"},
  {"fallback.voice_detail", "Waiting for satellite / ASR / LLM / TTS", "正在等待 satellite / ASR / LLM / TTS"},
  {"label.docker", "Docker", "Docker"},
  {"label.environment", "Environment and screen", "环境与屏幕"},
  {"label.homeassistant", "Home Assistant", "Home Assistant"},
  {"label.home_hub", "Home hub", "家庭中枢"},
  {"label.system_status", "System status", "系统状态"},
  {"label.ticker", "Focused status", "重点状态"},
  {"label.voice_event", "Voice assistant", "语音助手"},
  {"label.voice", "Voice pipeline", "语音管线"},
  {"tooltip.refresh", "Refresh status", "刷新状态"},
  {"tooltip.wake", "Wake screen", "唤醒屏幕"},
};

gboolean
ha_i18n_language_is_zh (void)
{
  const char *names[] = {"KUKUI_LANG", "LC_ALL", "LC_MESSAGES", "LANG"};

  for (guint i = 0; i < G_N_ELEMENTS (names); i++) {
    const char *value = g_getenv (names[i]);

    if (value == NULL || *value == '\0')
      continue;
    if (g_ascii_strncasecmp (value, "zh", 2) == 0)
      return TRUE;
    if (g_ascii_strncasecmp (value, "en", 2) == 0)
      return FALSE;
  }

  return TRUE;
}

const char *
ha_i18n_tr (const char *key)
{
  gboolean zh = ha_i18n_language_is_zh ();

  for (guint i = 0; i < G_N_ELEMENTS (translations); i++) {
    if (g_strcmp0 (translations[i].key, key) == 0)
      return zh ? translations[i].zh : translations[i].en;
  }

  return key;
}

static const char *
zh_weekday_name (gint day_of_week)
{
  switch (day_of_week) {
  case 1:
    return "星期一";
  case 2:
    return "星期二";
  case 3:
    return "星期三";
  case 4:
    return "星期四";
  case 5:
    return "星期五";
  case 6:
    return "星期六";
  case 7:
    return "星期日";
  default:
    return "";
  }
}

char *
ha_i18n_format_date_text (GDateTime *now)
{
  if (ha_i18n_language_is_zh ()) {
    g_autofree char *month_day = g_date_time_format (now, "%m月%d日");

    return g_strdup_printf ("%s %s", month_day, zh_weekday_name (g_date_time_get_day_of_week (now)));
  }

  return g_date_time_format (now, "%A, %B %d");
}
