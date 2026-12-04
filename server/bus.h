/*
 * bus.h - Files de messages entre les deux threads du serveur.
 *
 *   thread web  ──bus_to_agent()──►  thread passerelle (réveillé par un pipe)
 *   thread web  ◄──bus_to_web()────  thread passerelle (vidé après chaque mg_mgr_poll)
 *
 * Chaque thread reste propriétaire de ses sockets : aucun SSL* ni
 * mg_connection n'est jamais manipulé par un autre thread.
 */
#ifndef SRV_BUS_H
#define SRV_BUS_H

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"

/* Type interne (jamais envoyé sur le réseau) : demande de déconnexion d'un agent. */
#define BUS_KICK_AGENT 0xFF

typedef struct bus_msg {
  struct bus_msg *next;
  char agent[64];    /* destinataire (vers agent) ou agent source (vers web) */
  unsigned long ws;  /* connexion WebSocket cible, 0 = diffusion à tous */
  int binary;        /* vers web : trame binaire (image JPEG) */
  uint8_t type;      /* vers agent : type de message protocole */
  uint8_t *data;
  size_t len;
} bus_msg_t;

int bus_init(void);
int bus_agent_wakefd(void); /* à surveiller par poll() dans la passerelle */
void bus_agent_drain_wake(void);

void bus_to_agent(const char *agent, uint8_t type, const void *data, size_t len);
void bus_to_agent_json(const char *agent, uint8_t type, const cJSON *j);
bus_msg_t *bus_take_agent_msgs(void); /* liste FIFO, à libérer avec bus_free */

void bus_to_web(unsigned long ws, const char *agent, int binary, const void *data, size_t len);
void bus_to_web_json(unsigned long ws, const cJSON *j);
bus_msg_t *bus_take_web_msgs(void);

void bus_free(bus_msg_t *list);

#endif
