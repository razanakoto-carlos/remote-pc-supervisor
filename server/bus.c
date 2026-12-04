#include "bus.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "kvconf.h"

typedef struct {
  bus_msg_t *head, *tail;
  pthread_mutex_t lock;
} queue_t;

static queue_t q_agent = {NULL, NULL, PTHREAD_MUTEX_INITIALIZER};
static queue_t q_web = {NULL, NULL, PTHREAD_MUTEX_INITIALIZER};
static int wake_pipe[2] = {-1, -1};

int bus_init(void) {
  if (pipe(wake_pipe) != 0) return -1;
  for (int i = 0; i < 2; i++) fcntl(wake_pipe[i], F_SETFL, fcntl(wake_pipe[i], F_GETFL) | O_NONBLOCK);
  return 0;
}

int bus_agent_wakefd(void) { return wake_pipe[0]; }

void bus_agent_drain_wake(void) {
  char buf[256];
  while (read(wake_pipe[0], buf, sizeof buf) > 0) {
  }
}

static bus_msg_t *msg_new(const void *data, size_t len) {
  bus_msg_t *m = calloc(1, sizeof *m);
  if (!m) return NULL;
  if (len) {
    m->data = malloc(len);
    if (!m->data) {
      free(m);
      return NULL;
    }
    memcpy(m->data, data, len);
  }
  m->len = len;
  return m;
}

static void push(queue_t *q, bus_msg_t *m) {
  pthread_mutex_lock(&q->lock);
  if (q->tail) q->tail->next = m;
  else q->head = m;
  q->tail = m;
  pthread_mutex_unlock(&q->lock);
}

static bus_msg_t *take(queue_t *q) {
  pthread_mutex_lock(&q->lock);
  bus_msg_t *h = q->head;
  q->head = q->tail = NULL;
  pthread_mutex_unlock(&q->lock);
  return h;
}

void bus_to_agent(const char *agent, uint8_t type, const void *data, size_t len) {
  bus_msg_t *m = msg_new(data, len);
  if (!m) return;
  str_copy(m->agent, sizeof m->agent, agent);
  m->type = type;
  push(&q_agent, m);
  char c = 1;
  (void)!write(wake_pipe[1], &c, 1); /* réveille poll() de la passerelle */
}

void bus_to_agent_json(const char *agent, uint8_t type, const cJSON *j) {
  char *s = cJSON_PrintUnformatted(j);
  if (!s) return;
  bus_to_agent(agent, type, s, strlen(s));
  free(s);
}

bus_msg_t *bus_take_agent_msgs(void) { return take(&q_agent); }

void bus_to_web(unsigned long ws, const char *agent, int binary, const void *data, size_t len) {
  bus_msg_t *m = msg_new(data, len);
  if (!m) return;
  m->ws = ws;
  m->binary = binary;
  if (agent) str_copy(m->agent, sizeof m->agent, agent);
  push(&q_web, m);
}

void bus_to_web_json(unsigned long ws, const cJSON *j) {
  char *s = cJSON_PrintUnformatted(j);
  if (!s) return;
  bus_to_web(ws, NULL, 0, s, strlen(s));
  free(s);
}

bus_msg_t *bus_take_web_msgs(void) { return take(&q_web); }

void bus_free(bus_msg_t *list) {
  while (list) {
    bus_msg_t *n = list->next;
    free(list->data);
    free(list);
    list = n;
  }
}
