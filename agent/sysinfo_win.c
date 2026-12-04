/*
 * sysinfo_win.c - Collecte des informations système sous Windows.
 *
 * Même interface et mêmes champs JSON que sysinfo.c (Linux) : le serveur et
 * l'interface web n'ont pas à savoir de quel système vient la mesure.
 *
 *   identité     GetComputerNameExW, registre (ProductName, DisplayVersion)
 *   CPU          GetSystemTimes (différence entre deux lectures)
 *   mémoire      GlobalMemoryStatusEx
 *   disques      GetLogicalDriveStrings + GetDiskFreeSpaceEx
 *   réseau       GetAdaptersAddresses (iphlpapi)
 *   utilisateurs WTSEnumerateSessions (wtsapi32)
 *   processus    Toolhelp32 + GetProcessMemoryInfo (psapi)
 *
 * Toutes les chaînes Windows (UTF-16) sont converties en UTF-8 pour le JSON.
 * Pas de charge moyenne ni de température sous Windows : champs omis.
 */
#ifdef _WIN32

#include "sysinfo.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <wtsapi32.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "kvconf.h"

static double round1(double v) { return (double)(long long)(v * 10 + (v >= 0 ? 0.5 : -0.5)) / 10; }

static void utf8_from_wide(const wchar_t *w, char *out, size_t n) {
  if (n == 0) return;
  out[0] = '\0';
  if (!w) return;
  if (WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, NULL, NULL) == 0) out[n - 1] = '\0';
}

/* ------------------------------------------------------------------ */
/* Identité                                                            */
/* ------------------------------------------------------------------ */

static int reg_read_str(const wchar_t *name, wchar_t *out, DWORD bytes) {
  return RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", name,
                      RRF_RT_REG_SZ, NULL, out, &bytes) == ERROR_SUCCESS;
}

static DWORD windows_build(void) {
  wchar_t b[32];
  return reg_read_str(L"CurrentBuildNumber", b, sizeof b) ? (DWORD)wcstoul(b, NULL, 10) : 0;
}

static void os_pretty_name(char *out, size_t n) {
  wchar_t product[128] = L"Windows", display[64] = L"";
  reg_read_str(L"ProductName", product, sizeof product);
  reg_read_str(L"DisplayVersion", display, sizeof display);

  char p[128], d[64];
  utf8_from_wide(product, p, sizeof p);
  utf8_from_wide(display, d, sizeof d);
  /* Windows 11 garde « Windows 10 » dans ProductName : on corrige d'après le build. */
  if (windows_build() >= 22000 && !strncmp(p, "Windows 10", 10)) p[9] = '1';
  if (d[0]) snprintf(out, n, "%s (%s)", p, d);
  else str_copy(out, n, p);
}

void sysinfo_identity(char *hostname, size_t hlen, char *os, size_t olen) {
  wchar_t name[256];
  DWORD len = 256;
  if (GetComputerNameExW(ComputerNameDnsHostname, name, &len)) utf8_from_wide(name, hostname, hlen);
  else str_copy(hostname, hlen, "inconnu");
  os_pretty_name(os, olen);
}

/* ------------------------------------------------------------------ */
/* CPU                                                                 */
/* ------------------------------------------------------------------ */

static unsigned long long s_prev_idle, s_prev_total;
static int s_have_prev;

static unsigned long long ft64(FILETIME f) { return ((unsigned long long)f.dwHighDateTime << 32) | f.dwLowDateTime; }

static int read_cpu(unsigned long long *idle, unsigned long long *total) {
  FILETIME fi, fk, fu;
  if (!GetSystemTimes(&fi, &fk, &fu)) return -1;
  *idle = ft64(fi);
  *total = ft64(fk) + ft64(fu); /* le temps noyau inclut déjà le temps d'inactivité */
  return 0;
}

static double cpu_usage(void) {
  unsigned long long idle, total;
  if (read_cpu(&idle, &total) != 0) return 0;
  if (!s_have_prev) {
    s_prev_idle = idle, s_prev_total = total, s_have_prev = 1;
    Sleep(200); /* première mesure : petit échantillon */
    if (read_cpu(&idle, &total) != 0) return 0;
  }
  unsigned long long di = idle - s_prev_idle, dt = total - s_prev_total;
  s_prev_idle = idle, s_prev_total = total;
  if (dt == 0) return 0;
  return 100.0 * (double)(dt - di) / (double)dt;
}

/* ------------------------------------------------------------------ */
/* Disques                                                             */
/* ------------------------------------------------------------------ */

static double system_drive_free_pct(void) {
  wchar_t win[MAX_PATH] = L"C:\\";
  if (GetWindowsDirectoryW(win, MAX_PATH) >= 3) win[3] = L'\0'; /* « C:\ » */
  ULARGE_INTEGER avail, total, freeb;
  if (!GetDiskFreeSpaceExW(win, &avail, &total, &freeb) || total.QuadPart == 0) return 0;
  return 100.0 * (double)avail.QuadPart / (double)total.QuadPart;
}

static cJSON *disks_json(void) {
  cJSON *arr = cJSON_CreateArray();
  wchar_t drives[512];
  DWORD n = GetLogicalDriveStringsW(512, drives);
  if (n == 0 || n > 512) return arr;
  for (wchar_t *d = drives; *d; d += wcslen(d) + 1) {
    if (GetDriveTypeW(d) != DRIVE_FIXED) continue; /* disques internes uniquement */
    ULARGE_INTEGER avail, total, freeb;
    if (!GetDiskFreeSpaceExW(d, &avail, &total, &freeb) || total.QuadPart == 0) continue;

    wchar_t label[MAX_PATH + 1] = L"", fs[MAX_PATH + 1] = L"";
    GetVolumeInformationW(d, label, MAX_PATH + 1, NULL, NULL, NULL, fs, MAX_PATH + 1);
    char mount[16], dev[MAX_PATH * 3], fsname[64];
    utf8_from_wide(d, mount, sizeof mount);
    utf8_from_wide(label[0] ? label : d, dev, sizeof dev);
    utf8_from_wide(fs, fsname, sizeof fsname);

    double t = (double)total.QuadPart, a = (double)avail.QuadPart;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "mount", mount);
    cJSON_AddStringToObject(o, "device", dev);
    cJSON_AddStringToObject(o, "fs", fsname);
    cJSON_AddNumberToObject(o, "total_gb", round1(t / 1e9));
    cJSON_AddNumberToObject(o, "free_gb", round1(a / 1e9));
    cJSON_AddNumberToObject(o, "used_pct", round1(100.0 * (t - a) / t));
    cJSON_AddItemToArray(arr, o);
  }
  return arr;
}

/* ------------------------------------------------------------------ */
/* Réseau                                                              */
/* ------------------------------------------------------------------ */

static cJSON *net_json(void) {
  cJSON *arr = cJSON_CreateArray();
  ULONG size = 16384;
  IP_ADAPTER_ADDRESSES *list = NULL;
  ULONG rc = ERROR_BUFFER_OVERFLOW;
  for (int tries = 0; tries < 3 && rc == ERROR_BUFFER_OVERFLOW; tries++) {
    free(list);
    list = malloc(size);
    if (!list) return arr;
    rc = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                              NULL, list, &size);
  }
  if (rc != NO_ERROR) {
    free(list);
    return arr;
  }
  for (IP_ADAPTER_ADDRESSES *a = list; a; a = a->Next) {
    if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
    char iface[256];
    utf8_from_wide(a->FriendlyName, iface, sizeof iface);
    for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next) {
      int fam = u->Address.lpSockaddr->sa_family;
      if (fam != AF_INET && fam != AF_INET6) continue;
      char ip[INET6_ADDRSTRLEN];
      const void *src = fam == AF_INET ? (const void *)&((struct sockaddr_in *)u->Address.lpSockaddr)->sin_addr
                                       : (const void *)&((struct sockaddr_in6 *)u->Address.lpSockaddr)->sin6_addr;
      if (!inet_ntop(fam, src, ip, sizeof ip)) continue;
      if (fam == AF_INET6 && !strncmp(ip, "fe80", 4)) continue; /* lien-local */
      cJSON *o = cJSON_CreateObject();
      cJSON_AddStringToObject(o, "iface", iface);
      cJSON_AddStringToObject(o, "family", fam == AF_INET ? "ipv4" : "ipv6");
      cJSON_AddStringToObject(o, "address", ip);
      cJSON_AddBoolToObject(o, "up", a->OperStatus == IfOperStatusUp);
      cJSON_AddItemToArray(arr, o);
    }
  }
  free(list);
  return arr;
}

/* ------------------------------------------------------------------ */
/* Utilisateurs                                                        */
/* ------------------------------------------------------------------ */

/* Utilisateurs des sessions Windows actives ou déconnectées (bureau à distance). */
static cJSON *users_json(char *first, size_t flen) {
  cJSON *arr = cJSON_CreateArray();
  if (first) first[0] = '\0';
  WTS_SESSION_INFOW *sessions = NULL;
  DWORD count = 0;
  if (WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &sessions, &count)) {
    for (DWORD i = 0; i < count; i++) {
      wchar_t *wname = NULL;
      DWORD bytes = 0;
      if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, sessions[i].SessionId, WTSUserName, &wname,
                                       &bytes))
        continue;
      char name[128];
      utf8_from_wide(wname, name, sizeof name);
      WTSFreeMemory(wname);
      if (!name[0]) continue;
      int dup = 0;
      cJSON *it;
      cJSON_ArrayForEach(it, arr) if (!strcmp(it->valuestring, name)) dup = 1;
      if (dup) continue;
      cJSON_AddItemToArray(arr, cJSON_CreateString(name));
      /* L'utilisateur « principal » est celui de la session de l'agent. */
      if (first && sessions[i].State == WTSActive && !first[0]) str_copy(first, flen, name);
    }
    WTSFreeMemory(sessions);
  }
  if (first && !first[0]) {
    wchar_t w[256];
    DWORD n = 256;
    if (GetUserNameW(w, &n)) utf8_from_wide(w, first, flen);
  }
  return arr;
}

/* ------------------------------------------------------------------ */
/* Processus                                                           */
/* ------------------------------------------------------------------ */

typedef struct {
  DWORD pid;
  char name[64];
  unsigned long long rss_kb;
} proc_t;

static cJSON *processes_json(int *count) {
  proc_t top[5] = {0};
  int n = 0;
  cJSON *arr = cJSON_CreateArray();
  *count = 0;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return arr;
  PROCESSENTRY32W pe = {.dwSize = sizeof pe};
  for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
    n++;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
    if (!h) continue; /* processus système protégés */
    PROCESS_MEMORY_COUNTERS pmc = {.cb = sizeof pmc};
    BOOL got = GetProcessMemoryInfo(h, &pmc, sizeof pmc);
    CloseHandle(h);
    if (!got) continue;
    unsigned long long rss = pmc.WorkingSetSize / 1024;
    if (rss <= top[4].rss_kb) continue;
    proc_t p = {pe.th32ProcessID, "", rss};
    utf8_from_wide(pe.szExeFile, p.name, sizeof p.name);
    int i = 4;
    while (i > 0 && top[i - 1].rss_kb < rss) {
      top[i] = top[i - 1];
      i--;
    }
    top[i] = p;
  }
  CloseHandle(snap);
  for (int i = 0; i < 5 && top[i].rss_kb; i++) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "pid", (double)top[i].pid);
    cJSON_AddStringToObject(o, "name", top[i].name);
    cJSON_AddNumberToObject(o, "rss_mb", round1((double)top[i].rss_kb / 1024.0));
    cJSON_AddItemToArray(arr, o);
  }
  *count = n;
  return arr;
}

/* ------------------------------------------------------------------ */

static void memory(MEMORYSTATUSEX *m) {
  memset(m, 0, sizeof *m);
  m->dwLength = sizeof *m;
  GlobalMemoryStatusEx(m);
}

cJSON *sysinfo_heartbeat(void) {
  MEMORYSTATUSEX m;
  char user[128];
  memory(&m);
  cJSON_Delete(users_json(user, sizeof user));

  cJSON *j = cJSON_CreateObject();
  cJSON_AddNumberToObject(j, "cpu", round1(cpu_usage()));
  cJSON_AddNumberToObject(j, "mem_used_pct", (double)m.dwMemoryLoad);
  cJSON_AddNumberToObject(j, "disk_free_pct", round1(system_drive_free_pct()));
  cJSON_AddNumberToObject(j, "uptime", (double)(GetTickCount64() / 1000));
  cJSON_AddStringToObject(j, "user", user);
  return j;
}

cJSON *sysinfo_full(void) {
  char host[128], os[128], kernel[32];
  sysinfo_identity(host, sizeof host, os, sizeof os);
  snprintf(kernel, sizeof kernel, "Windows NT build %lu", (unsigned long)windows_build());

  SYSTEM_INFO si;
  GetNativeSystemInfo(&si);
  const char *arch = si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64   ? "x86_64"
                     : si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64 ? "aarch64"
                     : si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL ? "x86"
                                                                                 : "?";
  MEMORYSTATUSEX m;
  memory(&m);
  /* Fichier d'échange ≈ limite de mémoire engagée − mémoire physique. */
  double swap_total = m.ullTotalPageFile > m.ullTotalPhys ? (double)(m.ullTotalPageFile - m.ullTotalPhys) : 0;
  double swap_free = m.ullAvailPageFile > m.ullAvailPhys ? (double)(m.ullAvailPageFile - m.ullAvailPhys) : 0;
  if (swap_free > swap_total) swap_free = swap_total;

  cJSON *j = cJSON_CreateObject();
  cJSON_AddNumberToObject(j, "collected_at", (double)time(NULL));
  cJSON_AddStringToObject(j, "hostname", host);
  cJSON_AddStringToObject(j, "os", os);
  cJSON_AddStringToObject(j, "kernel", kernel);
  cJSON_AddStringToObject(j, "arch", arch);
  cJSON_AddNumberToObject(j, "uptime_s", (double)(GetTickCount64() / 1000));

  cJSON *cpu = cJSON_AddObjectToObject(j, "cpu");
  cJSON_AddNumberToObject(cpu, "cores", (double)si.dwNumberOfProcessors);
  cJSON_AddNumberToObject(cpu, "usage_pct", round1(cpu_usage()));

  cJSON *mem = cJSON_AddObjectToObject(j, "memory");
  cJSON_AddNumberToObject(mem, "total_mb", round1((double)m.ullTotalPhys / 1048576.0));
  cJSON_AddNumberToObject(mem, "available_mb", round1((double)m.ullAvailPhys / 1048576.0));
  cJSON_AddNumberToObject(mem, "used_pct", (double)m.dwMemoryLoad);
  cJSON_AddNumberToObject(mem, "swap_total_mb", round1(swap_total / 1048576.0));
  cJSON_AddNumberToObject(mem, "swap_free_mb", round1(swap_free / 1048576.0));

  cJSON_AddItemToObject(j, "disks", disks_json());
  cJSON_AddItemToObject(j, "network", net_json());
  cJSON_AddItemToObject(j, "users", users_json(NULL, 0));

  int nproc = 0;
  cJSON *top = processes_json(&nproc);
  cJSON_AddNumberToObject(j, "process_count", nproc);
  cJSON_AddItemToObject(j, "top_memory", top);
  return j;
}

#endif /* _WIN32 */
