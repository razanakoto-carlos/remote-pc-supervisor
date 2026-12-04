#include "log.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <time.h>

static int g_level = LOG_LVL_INFO;
static const char *g_prefix = "sup";
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

void log_set_level(int level) { g_level = level; }
void log_set_prefix(const char *prefix) { g_prefix = prefix; }

void log_msg(int level, const char *fmt, ...) {
  static const char *names[] = {"DEBUG", "INFO ", "WARN ", "ERROR"};
  if (level < g_level) return;
  if (level < 0 || level > LOG_LVL_ERROR) level = LOG_LVL_ERROR;

  char ts[32];
  time_t now = time(NULL);
  struct tm tm;
#ifdef _WIN32
  localtime_s(&tm, &now);
#else
  localtime_r(&now, &tm);
#endif
  strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tm);

  va_list ap;
  va_start(ap, fmt);
  pthread_mutex_lock(&g_lock);
  fprintf(stderr, "%s [%s] %s: ", ts, g_prefix, names[level]);
  vfprintf(stderr, fmt, ap);
  fputc('\n', stderr);
  fflush(stderr);
  pthread_mutex_unlock(&g_lock);
  va_end(ap);
}
