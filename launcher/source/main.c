// PKG Queue launcher payload: runs right after GoldHEN from the host page,
// starts the PKG Queue app (ANTI00001) and closes the web browser.
#include "ps4.h"

/* libjbc (sleirsgoevy): firmware-agnostic sandbox escape via GoldHEN's kexec (syscall 11) */
struct jbc_cred {
  uint32_t uid, ruid, svuid, rgid, svgid;
  uintptr_t prison, cdir, rdir, jdir;
  uint64_t sceProcType, sonyCred, sceProcCap;
};
int jbc_get_cred(struct jbc_cred *);
int jbc_jailbreak_cred(struct jbc_cred *);
int jbc_set_cred(const struct jbc_cred *);
SYSCALL(socketpair, 135);

#define APP_TITLE_ID     "ANTI00001"
#define BROWSER_TITLE_ID "NPXS20001"

typedef struct {
  uint32_t size;
  uint32_t user_id;
  uint32_t app_opt;
  uint64_t crash_report;
  uint32_t check_flag;
} LncAppParam;

static int (*sceSystemServiceLaunchApp)(const char *titleId, const char *argv[], LncAppParam *param);
static int (*sceLncUtilLaunchApp)(const char *titleId, const char *argv[], LncAppParam *param);
static int (*sceLncUtilGetAppId)(const char *titleId);
static int (*sceSystemServiceKillApp)(int appId, int opt, int method, int reason);

int _main(struct thread *td) {
  UNUSED(td);
  initKernel();
  initLibc();
  struct jbc_cred cred;
  if (jbc_get_cred(&cred) == 0 && jbc_jailbreak_cred(&cred) == 0) jbc_set_cred(&cred);
  initSysUtil();

  int ss = sceKernelLoadStartModule("/system/common/lib/libSceSystemService.sprx", 0, NULL, 0, 0, 0);
  getFunctionAddressByName(ss, "sceSystemServiceLaunchApp", &sceSystemServiceLaunchApp);
  getFunctionAddressByName(ss, "sceLncUtilLaunchApp", &sceLncUtilLaunchApp);
  getFunctionAddressByName(ss, "sceLncUtilGetAppId", &sceLncUtilGetAppId);
  getFunctionAddressByName(ss, "sceSystemServiceKillApp", &sceSystemServiceKillApp);

  int32_t user = getInitialUser();

  LncAppParam p;
  memset(&p, 0, sizeof(p));
  p.size = sizeof(p);
  p.user_id = (uint32_t)user;

  int ret = -1;
  if (sceSystemServiceLaunchApp) ret = sceSystemServiceLaunchApp(APP_TITLE_ID, NULL, &p);
  if (ret < 0 && sceLncUtilLaunchApp) ret = sceLncUtilLaunchApp(APP_TITLE_ID, NULL, &p);

  if (ret < 0) {
    printf_notification("PKG Queue: launch failed 0x%08X (is the app installed?)", ret);
  }

  // give the app a moment to come up, then close the browser (this kills our own process too)
  sceKernelUsleep(1500000);
  if (sceLncUtilGetAppId && sceSystemServiceKillApp) {
    int bid = sceLncUtilGetAppId(BROWSER_TITLE_ID);
    if (bid > 0) sceSystemServiceKillApp(bid, -1, 0, 0);
  }
  return 0;
}
