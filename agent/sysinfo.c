#include "sysinfo.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <ifaddrs.h>
#include <mntent.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include <utmpx.h>

#include "kvconf.h"

/* ------------------------------------------------------------------ */
/* Identité                                                            */
/* ------------------------------------------------------------------ */

static void os_pretty_name(char *out, size_t n) {
  FILE *f = fopen("/etc/os-release", "r");
  char line[256];
  str_copy(out, n, "Linux");
  if (!f) return;
  while (fgets(line, sizeof line, f)) {
    if (!strncmp(line, "PRETTY_NAME=", 12)) {
      char *v = line + 12;
      v[strcspn(v, "\r\n")] = '\0';
      if (*v == '"') {
        v++;
        char *q = strrchr(v, '"');
        if (q) *q = '\0';
      }
      str_copy(out, n, v);
      break;
    }
  }
  fclose(f);
}

void sysinfo_identity(char *hostname, size_t hlen, char *os, size_t olen) {
  if (gethostname(hostname, hlen) != 0) str_copy(hostname, hlen, "inconnu");
  hostname[hlen - 1] = '\0';
  os_pretty_name(os, olen);
}

/* ------------------------------------------------------------------ */
/* CPU (différence entre deux lectures de /proc/stat)                  */
/* ------------------------------------------------------------------ */

static unsigned long long s_prev_idle, s_prev_total;
static int s_have_prev;

static int read_cpu(unsigned long long *idle, unsigned long long *total) {
  FILE *f = fopen("/proc/stat", "r");
  if (!f) return -1;
  unsigned long long v[10] = {0};
  int n = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3],
                 &v[4], &v[5], &v[6], &v[7], &v[8], &v[9]);
  fclose(f);
  if (n < 4) return -1;
  *idle = v[3] + v[4]; /* idle + iowait */
  *total = 0;
  for (int i = 0; i < 8; i++) *total += v[i]; /* guest déjà compté dans user */
  return 0;
}

static double cpu_usage(void) {
  unsigned long long idle, total;
  if (read_cpu(&idle, &total) != 0) return 0;
  if (!s_have_prev) {
    /* Première mesure : petit échantillon de 200 ms. */
    s_prev_idle = idle, s_prev_total = total, s_have_prev = 1;
    struct timespec ts = {0, 200 * 1000000L};
    nanosleep(&ts, NULL);
    if (read_cpu(&idle, &total) != 0) return 0;
  }
  unsigned long long di = idle - s_prev_idle, dt = total - s_prev_total;
  s_prev_idle = idle, s_prev_total = total;
  if (dt == 0) return 0;
  return 100.0 * (double)(dt - di) / (double)dt;
}

/* ------------------------------------------------------------------ */
/* Mémoire                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
  unsigned long long total, available, swap_total, swap_free; /* kio */
} meminfo_t;

static void read_meminfo(meminfo_t *m) {
  memset(m, 0, sizeof *m);
  FILE *f = fopen("/proc/meminfo", "r");
  if (!f) return;
  char key[64];
  unsigned long long val;
  while (fscanf(f, "%63s %llu kB\n", key, &val) == 2) {
    if (!strcmp(key, "MemTotal:")) m->total = val;
    else if (!strcmp(key, "MemAvailable:")) m->available = val;
    else if (!strcmp(key, "SwapTotal:")) m->swap_total = val;
    else if (!strcmp(key, "SwapFree:")) m->swap_free = val;
  }
  fclose(f);
}

static double round1(double v) { return (double)(long long)(v * 10 + (v >= 0 ? 0.5 : -0.5)) / 10; }

/* ------------------------------------------------------------------ */
/* Disques                                                             */
/* ------------------------------------------------------------------ */

static int is_real_fs(const char *t) {
  static const char *ok[] = {"ext2", "ext3", "ext4", "xfs", "btrfs", "vfat", "exfat", "ntfs", "ntfs3",
                             "fuseblk", "f2fs", "zfs", "jfs", "reiserfs"};
  for (size_t i = 0; i < sizeof ok / sizeof *ok; i++)
    if (!strcmp(t, ok[i])) return 1;
  return 0;
}

static double root_free_pct(void) {
  struct statvfs s;
  if (statvfs("/", &s) != 0 || s.f_blocks == 0) return 0;
  return 100.0 * (double)s.f_bavail / (double)s.f_blocks;
}

static cJSON *disks_json(void) {
  cJSON *arr = cJSON_CreateArray();
  FILE *f = setmntent("/proc/mounts", "r");
  if (!f) return arr;
  char seen[16][128];
  int nseen = 0;
  struct mntent *m;
  while ((m = getmntent(f)) && nseen < 16) {
    if (!is_real_fs(m->mnt_type)) continue;
    int dup = 0;
    for (int i = 0; i < nseen; i++)
      if (!strcmp(seen[i], m->mnt_fsname)) dup = 1;
    if (dup) continue; /* sous-volumes btrfs : un seul affichage par périphérique */
    struct statvfs s;
    if (statvfs(m->mnt_dir, &s) != 0 || s.f_blocks == 0) continue;
    str_copy(seen[nseen++], sizeof seen[0], m->mnt_fsname);

    double bs = (double)s.f_frsize;
    double total = (double)s.f_blocks * bs, avail = (double)s.f_bavail * bs;
    cJSON *d = cJSON_CreateObject();
    cJSON_AddStringToObject(d, "mount", m->mnt_dir);
    cJSON_AddStringToObject(d, "device", m->mnt_fsname);
    cJSON_AddStringToObject(d, "fs", m->mnt_type);
    cJSON_AddNumberToObject(d, "total_gb", round1(total / 1e9));
    cJSON_AddNumberToObject(d, "free_gb", round1(avail / 1e9));
    cJSON_AddNumberToObject(d, "used_pct", round1(100.0 * (total - avail) / total));
    cJSON_AddItemToArray(arr, d);
  }
  endmntent(f);
  return arr;
}

/* ------------------------------------------------------------------ */
/* Réseau, utilisateurs, processus, température                        */
/* ------------------------------------------------------------------ */

static cJSON *net_json(void) {
  cJSON *arr = cJSON_CreateArray();
  struct ifaddrs *ifa, *it;
  if (getifaddrs(&ifa) != 0) return arr;
  for (it = ifa; it; it = it->ifa_next) {
    if (!it->ifa_addr || (it->ifa_flags & IFF_LOOPBACK)) continue;
    int fam = it->ifa_addr->sa_family;
    if (fam != AF_INET && fam != AF_INET6) continue;
    char ip[INET6_ADDRSTRLEN];
    const void *src = fam == AF_INET ? (const void *)&((struct sockaddr_in *)it->ifa_addr)->sin_addr
                                     : (const void *)&((struct sockaddr_in6 *)it->ifa_addr)->sin6_addr;
    if (!inet_ntop(fam, src, ip, sizeof ip)) continue;
    if (fam == AF_INET6 && !strncmp(ip, "fe80", 4)) continue; /* lien-local */
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "iface", it->ifa_name);
    cJSON_AddStringToObject(o, "family", fam == AF_INET ? "ipv4" : "ipv6");
    cJSON_AddStringToObject(o, "address", ip);
    cJSON_AddBoolToObject(o, "up", (it->ifa_flags & IFF_UP) != 0);
    cJSON_AddItemToArray(arr, o);
  }
  freeifaddrs(ifa);
  return arr;
}

static cJSON *users_json(char *first, size_t flen) {
  cJSON *arr = cJSON_CreateArray();
  if (first) first[0] = '\0';
  setutxent();
  struct utmpx *u;
  while ((u = getutxent())) {
    if (u->ut_type != USER_PROCESS || !u->ut_user[0]) continue;
    char name[sizeof u->ut_user + 1];
    memcpy(name, u->ut_user, sizeof u->ut_user);
    name[sizeof u->ut_user] = '\0';
    int dup = 0;
    cJSON *it;
    cJSON_ArrayForEach(it, arr) if (!strcmp(it->valuestring, name)) dup = 1;
    if (dup) continue;
    cJSON_AddItemToArray(arr, cJSON_CreateString(name));
    if (first && !first[0]) str_copy(first, flen, name);
  }
  endutxent();
  return arr;
}

typedef struct {
  int pid;
  char name[32];
  unsigned long long rss_kb;
} proc_t;

static cJSON *processes_json(int *count) {
  proc_t top[5] = {0};
  int n = 0;
  long page_kb = sysconf(_SC_PAGESIZE) / 1024;
  DIR *d = opendir("/proc");
  cJSON *arr = cJSON_CreateArray();
  *count = 0;
  if (!d) return arr;
  struct dirent *e;
  while ((e = readdir(d))) {
    if (!isdigit((unsigned char)e->d_name[0])) continue;
    n++;
    char path[64];
    unsigned long long size, rss;
    snprintf(path, sizeof path, "/proc/%s/statm", e->d_name);
    FILE *f = fopen(path, "r");
    if (!f) continue;
    int ok = fscanf(f, "%llu %llu", &size, &rss) == 2;
    fclose(f);
    if (!ok) continue;
    rss *= (unsigned long long)page_kb;
    if (rss <= top[4].rss_kb) continue;
    proc_t p = {atoi(e->d_name), "", rss};
    snprintf(path, sizeof path, "/proc/%s/comm", e->d_name);
    f = fopen(path, "r");
    if (f) {
      if (fgets(p.name, sizeof p.name, f)) p.name[strcspn(p.name, "\n")] = '\0';
      fclose(f);
    }
    int i = 4;
    while (i > 0 && top[i - 1].rss_kb < rss) {
      top[i] = top[i - 1];
      i--;
    }
    top[i] = p;
  }
  closedir(d);
  for (int i = 0; i < 5 && top[i].rss_kb; i++) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "pid", top[i].pid);
    cJSON_AddStringToObject(o, "name", top[i].name);
    cJSON_AddNumberToObject(o, "rss_mb", round1((double)top[i].rss_kb / 1024.0));
    cJSON_AddItemToArray(arr, o);
  }
  *count = n;
  return arr;
}

static double max_temperature(void) {
  double best = -1;
  for (int i = 0; i < 16; i++) {
    char path[64];
    snprintf(path, sizeof path, "/sys/class/thermal/thermal_zone%d/temp", i);
    FILE *f = fopen(path, "r");
    if (!f) continue;
    long milli;
    if (fscanf(f, "%ld", &milli) == 1 && milli / 1000.0 > best) best = milli / 1000.0;
    fclose(f);
  }
  return best;
}

/* ------------------------------------------------------------------ */

cJSON *sysinfo_heartbeat(void) {
  meminfo_t m;
  struct sysinfo si;
  char user[64];
  read_meminfo(&m);
  sysinfo(&si);
  cJSON *u = users_json(user, sizeof user);
  cJSON_Delete(u);

  cJSON *j = cJSON_CreateObject();
  cJSON_AddNumberToObject(j, "cpu", round1(cpu_usage()));
  cJSON_AddNumberToObject(j, "mem_used_pct",
                          m.total ? round1(100.0 * (double)(m.total - m.available) / (double)m.total) : 0);
  cJSON_AddNumberToObject(j, "disk_free_pct", round1(root_free_pct()));
  cJSON_AddNumberToObject(j, "uptime", (double)si.uptime);
  cJSON_AddStringToObject(j, "user", user);
  return j;
}

cJSON *sysinfo_full(void) {
  char host[128], os[128];
  struct utsname un;
  struct sysinfo si;
  meminfo_t m;
  sysinfo_identity(host, sizeof host, os, sizeof os);
  uname(&un);
  sysinfo(&si);
  read_meminfo(&m);

  cJSON *j = cJSON_CreateObject();
  cJSON_AddNumberToObject(j, "collected_at", (double)time(NULL));
  cJSON_AddStringToObject(j, "hostname", host);
  cJSON_AddStringToObject(j, "os", os);
  cJSON_AddStringToObject(j, "kernel", un.release);
  cJSON_AddStringToObject(j, "arch", un.machine);
  cJSON_AddNumberToObject(j, "uptime_s", (double)si.uptime);

  cJSON *cpu = cJSON_AddObjectToObject(j, "cpu");
  cJSON_AddNumberToObject(cpu, "cores", (double)sysconf(_SC_NPROCESSORS_ONLN));
  cJSON_AddNumberToObject(cpu, "usage_pct", round1(cpu_usage()));
  double load[3] = {0};
  if (getloadavg(load, 3) == 3) {
    cJSON *l = cJSON_AddArrayToObject(cpu, "load");
    for (int i = 0; i < 3; i++) cJSON_AddItemToArray(l, cJSON_CreateNumber((double)(long long)(load[i] * 100 + 0.5) / 100));
  }
  double t = max_temperature();
  if (t > 0) cJSON_AddNumberToObject(cpu, "temp_c", round1(t));

  cJSON *mem = cJSON_AddObjectToObject(j, "memory");
  cJSON_AddNumberToObject(mem, "total_mb", round1((double)m.total / 1024.0));
  cJSON_AddNumberToObject(mem, "available_mb", round1((double)m.available / 1024.0));
  cJSON_AddNumberToObject(mem, "used_pct",
                          m.total ? round1(100.0 * (double)(m.total - m.available) / (double)m.total) : 0);
  cJSON_AddNumberToObject(mem, "swap_total_mb", round1((double)m.swap_total / 1024.0));
  cJSON_AddNumberToObject(mem, "swap_free_mb", round1((double)m.swap_free / 1024.0));

  cJSON_AddItemToObject(j, "disks", disks_json());
  cJSON_AddItemToObject(j, "network", net_json());
  cJSON_AddItemToObject(j, "users", users_json(NULL, 0));

  int nproc = 0;
  cJSON *top = processes_json(&nproc);
  cJSON_AddNumberToObject(j, "process_count", nproc);
  cJSON_AddItemToObject(j, "top_memory", top);
  return j;
}
