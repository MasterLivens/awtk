/**
 * File:   process_os.c
 * Author: AWTK Develop Team
 * Brief:  child process with pipes (platform implementation)
 */

#include "tkc/process.h"
#include "tkc/platform.h"
#include "tkc/mutex.h"
#include "tkc/mem.h"
#include "tkc/utf8.h"
#include "tkc/utils.h"
#include "tkc/log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <wchar.h>
#include <signal.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <poll.h>
extern char** environ;
#endif

struct _tk_process_t {
#ifdef _WIN32
  HANDLE h_proc;
  HANDLE h_thread;
  HANDLE h_job;
  HANDLE h_in;
  HANDLE h_out;
#else
  pid_t pid;
  int fd_in;
  int fd_out;
#endif
  tk_mutex_t* lock;
  bool_t started;
  bool_t exited;
  bool_t exit_known;
  int32_t exit_code;
};

tk_process_t* tk_process_create(void) {
  tk_process_t* p = TKMEM_ZALLOC(tk_process_t);
  if (p == NULL) return NULL;
  p->lock = tk_mutex_create();
#ifdef _WIN32
  p->h_proc = NULL;
  p->h_thread = NULL;
  p->h_job = NULL;
  p->h_in = NULL;
  p->h_out = NULL;
#else
  p->pid = -1;
  p->fd_in = -1;
  p->fd_out = -1;
#endif
  return p;
}

#ifdef _WIN32

static wchar_t* proc_u8_to_w(const char* s) {
  size_t len;
  wchar_t* out;
  if (s == NULL) return NULL;
  len = strlen(s);
  out = (wchar_t*)TKMEM_ALLOC(sizeof(wchar_t) * (len + 1));
  if (out == NULL) return NULL;
  tk_utf8_to_utf16(s, out, (uint32_t)(len + 1));
  return out;
}

static char* proc_w_to_u8(const wchar_t* w) {
  if (w == NULL) return NULL;
  return tk_utf8_dup_utf16(w, -1);
}

static bool_t arg_is_batch(const char* path) {
  const char* dot;
  if (path == NULL) return FALSE;
  dot = strrchr(path, '.');
  if (dot == NULL) return FALSE;
  return (tk_str_ieq(dot + 1, "cmd") || tk_str_ieq(dot + 1, "bat")) ? TRUE : FALSE;
}

/* Windows 命令行引号规则：参数里有空格/引号/制表符就用双引号包起来，引号前的反斜杠翻倍。 */
static void append_quoted_arg(str_t* s, const char* arg) {
  size_t i;
  size_t len = arg == NULL ? 0 : strlen(arg);
  bool_t need_quote = FALSE;
  if (len == 0) {
    str_append(s, "\"\"");
    return;
  }
  for (i = 0; i < len; i++) {
    if (arg[i] == ' ' || arg[i] == '\t' || arg[i] == '"' || arg[i] == '\n') {
      need_quote = TRUE;
      break;
    }
  }
  if (!need_quote) {
    str_append(s, arg);
    return;
  }
  str_append_char(s, '"');
  for (i = 0; i < len; i++) {
    size_t bs = 0;
    while (i < len && arg[i] == '\\') {
      bs++;
      i++;
    }
    if (i == len) {
      size_t k;
      for (k = 0; k < bs * 2; k++) str_append_char(s, '\\');
      break;
    }
    if (arg[i] == '"') {
      size_t k;
      for (k = 0; k < bs * 2 + 1; k++) str_append_char(s, '\\');
      str_append_char(s, '"');
    } else {
      size_t k;
      for (k = 0; k < bs; k++) str_append_char(s, '\\');
      str_append_char(s, arg[i]);
    }
  }
  str_append_char(s, '"');
}

/* cmd.exe 元字符替换（批处理路径才过 shell）：防命令注入；正常路径不会碰到这些字符。 */
static char* sanitize_for_cmd(const char* s) {
  char* out;
  size_t i, j = 0;
  if (s == NULL) return NULL;
  out = (char*)TKMEM_ALLOC(strlen(s) + 1);
  if (out == NULL) return NULL;
  for (i = 0; s[i] != '\0'; i++) {
    char c = s[i];
    if (c == '%' || c == '&' || c == '|' || c == '^' || c == '<' || c == '>' || c == '(' ||
        c == ')' || c == '!' || c == '\n' || c == '\r' || (unsigned char)c < 0x20) {
      out[j++] = '_';
    } else {
      out[j++] = c;
    }
  }
  out[j] = '\0';
  return out;
}

static wchar_t* build_env_block_w(char* const* env) {
  size_t total = 1;
  size_t pos = 0;
  int32_t i;
  wchar_t* out;
  if (env == NULL) return NULL;
  for (i = 0; env[i] != NULL; i++) total += strlen(env[i]) + 2;
  out = (wchar_t*)TKMEM_ALLOC(sizeof(wchar_t) * (total + 1));
  if (out == NULL) return NULL;
  for (i = 0; env[i] != NULL; i++) {
    wchar_t* w = proc_u8_to_w(env[i]);
    size_t len;
    if (w == NULL) continue;
    len = wcslen(w);
    memcpy(out + pos, w, sizeof(wchar_t) * (len + 1));
    pos += len + 1;
    TKMEM_FREE(w);
  }
  out[pos] = L'\0';
  return out;
}

static ret_t process_start_win_cmd(tk_process_t* process, const char* cwd, wchar_t* w_cmd,
                                   char* const* env, const char* stderr_log, char** err_msg,
                                   const char* label) {
  SECURITY_ATTRIBUTES sa;
  HANDLE in_read = NULL, out_write = NULL;
  HANDLE h_err = NULL;
  STARTUPINFOW si;
  PROCESS_INFORMATION pi_info;
  wchar_t* w_cwd = NULL;
  wchar_t* env_block = NULL;

  memset(&sa, 0, sizeof(sa));
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;
  if (!CreatePipe(&in_read, &(process->h_in), &sa, 0) ||
      !CreatePipe(&(process->h_out), &out_write, &sa, 0)) {
    if (err_msg != NULL) *err_msg = tk_strdup("Failed to create the pipe.");
    goto fail;
  }
  SetHandleInformation(process->h_in, HANDLE_FLAG_INHERIT, 0);
  SetHandleInformation(process->h_out, HANDLE_FLAG_INHERIT, 0);

  if (stderr_log != NULL && stderr_log[0] != '\0') {
    wchar_t* wlog = proc_u8_to_w(stderr_log);
    if (wlog != NULL) {
      h_err = CreateFileW(wlog, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                          CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
      TKMEM_FREE(wlog);
    }
  }
  if (h_err == NULL || h_err == INVALID_HANDLE_VALUE) {
    h_err = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  }

  memset(&si, 0, sizeof(si));
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = in_read;
  si.hStdOutput = out_write;
  si.hStdError = h_err;

  if (cwd != NULL && cwd[0] != '\0') w_cwd = proc_u8_to_w(cwd);
  env_block = build_env_block_w(env);

  memset(&pi_info, 0, sizeof(pi_info));
  {
    DWORD flags = CREATE_NO_WINDOW | (env_block != NULL ? CREATE_UNICODE_ENVIRONMENT : 0);
    BOOL ok = CreateProcessW(NULL, w_cmd, NULL, NULL, TRUE, flags, env_block, w_cwd, &si, &pi_info);
    if (env_block != NULL) TKMEM_FREE(env_block);
    env_block = NULL;
    if (!ok) {
      DWORD code = GetLastError();
      log_warn("tk_process: CreateProcess failed (%lu): %s\n", (unsigned long)code,
               label == NULL ? "?" : label);
      if (err_msg != NULL) {
        char buf[128];
        tk_snprintf(buf, sizeof(buf), "CreateProcess failed (%lu)", (unsigned long)code);
        *err_msg = tk_strdup(buf);
      }
      goto fail;
    }
  }
  process->h_proc = pi_info.hProcess;
  process->h_thread = pi_info.hThread;
  process->started = TRUE;
  process->exited = FALSE;
  process->exit_known = FALSE;
  process->exit_code = 0;

  process->h_job = CreateJobObjectW(NULL, NULL);
  if (process->h_job != NULL) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim;
    memset(&lim, 0, sizeof(lim));
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(process->h_job, JobObjectExtendedLimitInformation, &lim, sizeof(lim));
    if (!AssignProcessToJobObject(process->h_job, process->h_proc)) {
      CloseHandle(process->h_job);
      process->h_job = NULL;
    }
  }

  CloseHandle(in_read);
  CloseHandle(out_write);
  if (h_err != NULL && h_err != INVALID_HANDLE_VALUE) CloseHandle(h_err);
  TKMEM_FREE(w_cwd);
  return RET_OK;

fail:
  if (in_read != NULL) CloseHandle(in_read);
  if (out_write != NULL) CloseHandle(out_write);
  if (h_err != NULL && h_err != INVALID_HANDLE_VALUE) CloseHandle(h_err);
  if (process->h_in != NULL) {
    CloseHandle(process->h_in);
    process->h_in = NULL;
  }
  if (process->h_out != NULL) {
    CloseHandle(process->h_out);
    process->h_out = NULL;
  }
  TKMEM_FREE(w_cwd);
  TKMEM_FREE(env_block);
  return RET_FAIL;
}

ret_t tk_process_start(tk_process_t* process, const char* cwd, char* const* argv,
                       char* const* env, const char* stderr_log, char** err_msg) {
  wchar_t* w_cmd = NULL;
  str_t cmd;
  bool_t batch;
  ret_t ret;
  if (err_msg != NULL) *err_msg = NULL;
  if (process == NULL || argv == NULL || argv[0] == NULL) return RET_BAD_PARAMS;

  batch = arg_is_batch(argv[0]);
  str_init(&cmd, 512);
  if (batch) {
    char* comspec = platform_get_env("ComSpec");
    str_t in;
    int32_t i;
    str_init(&in, 256);
    for (i = 0; argv[i] != NULL; i++) {
      char* safe = i == 0 ? NULL : sanitize_for_cmd(argv[i]);
      if (i > 0) str_append_char(&in, ' ');
      append_quoted_arg(&in, safe == NULL ? argv[i] : safe);
      TKMEM_FREE(safe);
    }
    str_append_char(&cmd, '"');
    str_append(&cmd, (comspec != NULL && comspec[0] != '\0') ? comspec : "cmd.exe");
    str_append(&cmd, "\" /s /c \"");
    str_append(&cmd, in.str == NULL ? "" : in.str);
    str_append_char(&cmd, '"');
    str_reset(&in);
    TKMEM_FREE(comspec);
  } else {
    int32_t i;
    for (i = 0; argv[i] != NULL; i++) {
      if (i > 0) str_append_char(&cmd, ' ');
      append_quoted_arg(&cmd, argv[i]);
    }
  }
  w_cmd = proc_u8_to_w(cmd.str);
  str_reset(&cmd);
  if (w_cmd == NULL) {
    if (err_msg != NULL) *err_msg = tk_strdup("failed to build command line");
    return RET_FAIL;
  }
  ret = process_start_win_cmd(process, cwd, w_cmd, env, stderr_log, err_msg, argv[0]);
  TKMEM_FREE(w_cmd);
  return ret;
}

ret_t tk_process_start_shell(tk_process_t* process, const char* cwd, const char* cmdline,
                             char* const* env, const char* stderr_log, char** err_msg) {
  char* comspec = NULL;
  char* full = NULL;
  wchar_t* w_cmd = NULL;
  ret_t ret;
  if (err_msg != NULL) *err_msg = NULL;
  if (process == NULL || cmdline == NULL) return RET_BAD_PARAMS;
  comspec = platform_get_env("ComSpec");
  full = (char*)TKMEM_ALLOC(strlen(cmdline) + strlen(comspec == NULL ? "" : comspec) + 64);
  if (full == NULL) {
    TKMEM_FREE(comspec);
    return RET_OOM;
  }
  tk_snprintf(full, strlen(cmdline) + strlen(comspec == NULL ? "" : comspec) + 64,
              "\"%s\" /s /c \"%s\"", (comspec != NULL && comspec[0] != '\0') ? comspec : "cmd.exe",
              cmdline);
  w_cmd = proc_u8_to_w(full);
  TKMEM_FREE(full);
  TKMEM_FREE(comspec);
  if (w_cmd == NULL) {
    if (err_msg != NULL) *err_msg = tk_strdup("failed to build command line");
    return RET_FAIL;
  }
  ret = process_start_win_cmd(process, cwd, w_cmd, env, stderr_log, err_msg, cmdline);
  TKMEM_FREE(w_cmd);
  return ret;
}

/* >0 读到数据，0 结束，-1 错误，-2 超时 */
static int32_t process_read_timeout(tk_process_t* process, void* buf, int32_t size,
                                    int32_t timeout_ms) {
  DWORD wait_ms = timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms;
  DWORD got = 0;
  if (process == NULL || process->h_out == NULL || buf == NULL || size <= 0) return 0;
  if (WaitForSingleObject(process->h_out, wait_ms) == WAIT_TIMEOUT) return -2;
  if (!ReadFile(process->h_out, buf, (DWORD)size, &got, NULL)) {
    DWORD err = GetLastError();
    if (err == ERROR_BROKEN_PIPE || err == ERROR_HANDLE_EOF || err == ERROR_OPERATION_ABORTED) {
      return 0;
    }
    return -1;
  }
  return (int32_t)got;
}

int32_t tk_process_read(tk_process_t* process, void* buf, int32_t size) {
  DWORD got = 0;
  if (process == NULL || process->h_out == NULL || buf == NULL || size <= 0) return -1;
  if (!ReadFile(process->h_out, buf, (DWORD)size, &got, NULL)) {
    DWORD err = GetLastError();
    if (err == ERROR_BROKEN_PIPE || err == ERROR_HANDLE_EOF || err == ERROR_OPERATION_ABORTED) {
      return 0;
    }
    return -1;
  }
  return (int32_t)got;
}

bool_t tk_process_write(tk_process_t* process, const void* buf, int32_t size) {
  bool_t ok = FALSE;
  if (process == NULL || buf == NULL || size <= 0) return FALSE;
  if (process->lock != NULL) tk_mutex_lock(process->lock);
  if (process->h_in != NULL) {
    const char* p = (const char*)buf;
    int32_t off = 0;
    ok = TRUE;
    while (off < size) {
      DWORD wr = 0;
      if (!WriteFile(process->h_in, p + off, (DWORD)(size - off), &wr, NULL) || wr == 0) {
        ok = FALSE;
        break;
      }
      off += (int32_t)wr;
    }
  }
  if (process->lock != NULL) tk_mutex_unlock(process->lock);
  return ok;
}

void tk_process_close_stdin(tk_process_t* process) {
  if (process == NULL) return;
  if (process->lock != NULL) tk_mutex_lock(process->lock);
  if (process->h_in != NULL) {
    CloseHandle(process->h_in);
    process->h_in = NULL;
  }
  if (process->lock != NULL) tk_mutex_unlock(process->lock);
}

static bool_t process_poll_exit(tk_process_t* process) {
  DWORD code = 0;
  if (process == NULL || !process->started) return TRUE;
  if (process->exited) return TRUE;
  if (process->h_proc != NULL && WaitForSingleObject(process->h_proc, 0) == WAIT_OBJECT_0) {
    if (GetExitCodeProcess(process->h_proc, &code)) {
      process->exit_code = (int32_t)code;
      process->exit_known = TRUE;
    }
    process->exited = TRUE;
  }
  return process->exited;
}

bool_t tk_process_is_alive(tk_process_t* process) {
  if (process == NULL || !process->started) return FALSE;
  return process_poll_exit(process) ? FALSE : TRUE;
}

bool_t tk_process_get_exit_code(tk_process_t* process, int32_t* exit_code) {
  if (process == NULL || exit_code == NULL || !process->started) return FALSE;
  process_poll_exit(process);
  if (!process->exited) return FALSE;
  *exit_code = process->exit_code;
  return TRUE;
}

bool_t tk_process_wait_exit(tk_process_t* process, int32_t timeout_ms) {
  if (process == NULL || !process->started) return TRUE;
  if (process_poll_exit(process)) return TRUE;
  if (timeout_ms < 0) timeout_ms = 0;
  if (process->h_proc != NULL &&
      WaitForSingleObject(process->h_proc, (DWORD)timeout_ms) == WAIT_OBJECT_0) {
    process_poll_exit(process);
    return TRUE;
  }
  return FALSE;
}

void tk_process_terminate(tk_process_t* process) {
  if (process == NULL || !process->started) return;
  tk_process_close_stdin(process);
  if (!process_poll_exit(process)) {
    if (process->h_job != NULL) {
      CloseHandle(process->h_job);
      process->h_job = NULL;
    }
    if (process->h_proc != NULL) {
      TerminateProcess(process->h_proc, 1);
      WaitForSingleObject(process->h_proc, 1000);
    }
  }
  if (process->h_job != NULL) {
    CloseHandle(process->h_job);
    process->h_job = NULL;
  }
  if (process->h_out != NULL) CancelIoEx(process->h_out, NULL);
}

void tk_process_destroy(tk_process_t* process) {
  if (process == NULL) return;
  if (process->started) {
    tk_process_terminate(process);
    process_poll_exit(process);
  }
  if (process->h_proc != NULL) {
    CloseHandle(process->h_proc);
    process->h_proc = NULL;
  }
  if (process->h_thread != NULL) {
    CloseHandle(process->h_thread);
    process->h_thread = NULL;
  }
  if (process->h_job != NULL) {
    CloseHandle(process->h_job);
    process->h_job = NULL;
  }
  if (process->h_out != NULL) {
    CloseHandle(process->h_out);
    process->h_out = NULL;
  }
  tk_process_close_stdin(process);
  if (process->lock != NULL) {
    tk_mutex_destroy(process->lock);
    process->lock = NULL;
  }
  TKMEM_FREE(process);
}

void tk_process_detach(tk_process_t* process) {
  if (process == NULL) return;
  if (process->h_job != NULL) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim;
    memset(&lim, 0, sizeof(lim));
    lim.BasicLimitInformation.LimitFlags = 0;
    SetInformationJobObject(process->h_job, JobObjectExtendedLimitInformation, &lim, sizeof(lim));
    CloseHandle(process->h_job);
    process->h_job = NULL;
  }
  if (process->h_proc != NULL) {
    CloseHandle(process->h_proc);
    process->h_proc = NULL;
  }
  if (process->h_thread != NULL) {
    CloseHandle(process->h_thread);
    process->h_thread = NULL;
  }
  if (process->h_out != NULL) {
    CloseHandle(process->h_out);
    process->h_out = NULL;
  }
  if (process->h_in != NULL) {
    CloseHandle(process->h_in);
    process->h_in = NULL;
  }
  if (process->lock != NULL) {
    tk_mutex_destroy(process->lock);
    process->lock = NULL;
  }
  TKMEM_FREE(process);
}

#else /*_WIN32*/

static ret_t process_start_posix(tk_process_t* process, const char* cwd, char* const* argv,
                                 char* const* env, const char* stderr_log, char** err_msg) {
  int in_pipe[2] = {-1, -1};
  int out_pipe[2] = {-1, -1};
  int err_fd = -1;
  pid_t pid;
  if (err_msg != NULL) *err_msg = NULL;
  if (process == NULL || argv == NULL || argv[0] == NULL) return RET_BAD_PARAMS;

  signal(SIGPIPE, SIG_IGN);
  if (pipe(in_pipe) != 0 || pipe(out_pipe) != 0) {
    if (err_msg != NULL) *err_msg = tk_strdup("Failed to create the pipe.");
    goto fail;
  }
  if (stderr_log != NULL && stderr_log[0] != '\0') {
    err_fd = open(stderr_log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  }
  if (err_fd < 0) {
    err_fd = open("/dev/null", O_WRONLY);
  }

  pid = fork();
  if (pid < 0) {
    if (err_msg != NULL) *err_msg = tk_strdup("fork failed");
    goto fail;
  }
  if (pid == 0) {
    setpgid(0, 0);
    if (dup2(in_pipe[0], STDIN_FILENO) < 0 || dup2(out_pipe[1], STDOUT_FILENO) < 0) _exit(127);
    if (err_fd >= 0) {
      dup2(err_fd, STDERR_FILENO);
      close(err_fd);
    }
    close(in_pipe[0]);
    close(in_pipe[1]);
    close(out_pipe[0]);
    close(out_pipe[1]);
    if (cwd != NULL && cwd[0] != '\0' && chdir(cwd) != 0) _exit(127);
    if (env != NULL) environ = (char**)env;
    execvp(argv[0], argv);
    _exit(127);
  }
  setpgid(pid, pid);
  close(in_pipe[0]);
  in_pipe[0] = -1;
  close(out_pipe[1]);
  out_pipe[1] = -1;
  if (err_fd >= 0) close(err_fd);
  process->pid = pid;
  process->fd_in = in_pipe[1];
  process->fd_out = out_pipe[0];
  process->started = TRUE;
  process->exited = FALSE;
  process->exit_known = FALSE;
  return RET_OK;

fail:
  if (in_pipe[0] >= 0) close(in_pipe[0]);
  if (in_pipe[1] >= 0) close(in_pipe[1]);
  if (out_pipe[0] >= 0) close(out_pipe[0]);
  if (out_pipe[1] >= 0) close(out_pipe[1]);
  if (err_fd >= 0) close(err_fd);
  return RET_FAIL;
}


ret_t tk_process_start(tk_process_t* process, const char* cwd, char* const* argv,
                       char* const* env, const char* stderr_log, char** err_msg) {
  return process_start_posix(process, cwd, argv, env, stderr_log, err_msg);
}

ret_t tk_process_start_shell(tk_process_t* process, const char* cwd, const char* cmdline,
                             char* const* env, const char* stderr_log, char** err_msg) {
  char* argv[4];
  if (process == NULL || cmdline == NULL) return RET_BAD_PARAMS;
  argv[0] = (char*)"/bin/sh";
  argv[1] = (char*)"-c";
  argv[2] = (char*)cmdline;
  argv[3] = NULL;
  return process_start_posix(process, cwd, argv, env, stderr_log, err_msg);
}

int32_t tk_process_read(tk_process_t* process, void* buf, int32_t size) {
  ssize_t n;
  if (process == NULL || process->fd_out < 0 || buf == NULL || size <= 0) return 0;
  n = read(process->fd_out, buf, (size_t)size);
  if (n < 0) {
    if (errno == EINTR) return 0;
    return -1;
  }
  return (int32_t)n;
}

/* >0 读到数据，0 结束，-1 错误，-2 超时 */
static int32_t process_read_timeout(tk_process_t* process, void* buf, int32_t size,
                                    int32_t timeout_ms) {
  struct pollfd pfd;
  int r;
  if (process == NULL || process->fd_out < 0 || buf == NULL || size <= 0) return 0;
  pfd.fd = process->fd_out;
  pfd.events = POLLIN;
  pfd.revents = 0;
  do {
    r = poll(&pfd, 1, timeout_ms);
  } while (r < 0 && errno == EINTR);
  if (r == 0) return -2;
  if (r < 0) return -1;
  r = (int32_t)read(process->fd_out, buf, (size_t)size);
  if (r < 0) {
    if (errno == EINTR || errno == EAGAIN) return 0;
    return -1;
  }
  return r;
}

bool_t tk_process_write(tk_process_t* process, const void* buf, int32_t size) {
  bool_t ok = FALSE;
  if (process == NULL || buf == NULL || size <= 0) return FALSE;
  if (process->lock != NULL) tk_mutex_lock(process->lock);
  if (process->fd_in >= 0) {
    const char* p = (const char*)buf;
    int32_t off = 0;
    ok = TRUE;
    while (off < size) {
      ssize_t wr = write(process->fd_in, p + off, (size_t)(size - off));
      if (wr <= 0) {
        if (wr < 0 && errno == EINTR) continue;
        ok = FALSE;
        break;
      }
      off += (int32_t)wr;
    }
  }
  if (process->lock != NULL) tk_mutex_unlock(process->lock);
  return ok;
}

void tk_process_close_stdin(tk_process_t* process) {
  if (process == NULL) return;
  if (process->lock != NULL) tk_mutex_lock(process->lock);
  if (process->fd_in >= 0) {
    close(process->fd_in);
    process->fd_in = -1;
  }
  if (process->lock != NULL) tk_mutex_unlock(process->lock);
}

static bool_t process_poll_exit(tk_process_t* process) {
  int st = 0;
  pid_t r;
  if (process == NULL || !process->started) return TRUE;
  if (process->exited) return TRUE;
  if (process->pid <= 0) {
    process->exited = TRUE;
    return TRUE;
  }
  r = waitpid(process->pid, &st, WNOHANG);
  if (r == process->pid) {
    if (WIFEXITED(st)) {
      process->exit_code = WEXITSTATUS(st);
      process->exit_known = TRUE;
    } else if (WIFSIGNALED(st)) {
      process->exit_code = 128 + WTERMSIG(st);
      process->exit_known = TRUE;
    }
    process->exited = TRUE;
  } else if (r < 0 && errno == ECHILD) {
    process->exited = TRUE;
  }
  return process->exited;
}

bool_t tk_process_is_alive(tk_process_t* process) {
  if (process == NULL || !process->started) return FALSE;
  return process_poll_exit(process) ? FALSE : TRUE;
}

bool_t tk_process_get_exit_code(tk_process_t* process, int32_t* exit_code) {
  if (process == NULL || exit_code == NULL || !process->started) return FALSE;
  process_poll_exit(process);
  if (!process->exited) return FALSE;
  *exit_code = process->exit_code;
  return TRUE;
}

bool_t tk_process_wait_exit(tk_process_t* process, int32_t timeout_ms) {
  int64_t deadline;
  if (process == NULL || !process->started) return TRUE;
  if (process_poll_exit(process)) return TRUE;
  if (timeout_ms < 0) timeout_ms = 0;
  deadline = get_time_ms64() + (uint64_t)timeout_ms;
  while (get_time_ms64() < deadline) {
    if (process_poll_exit(process)) return TRUE;
    usleep(20000);
  }
  return process_poll_exit(process);
}

void tk_process_terminate(tk_process_t* process) {
  if (process == NULL || !process->started) return;
  tk_process_close_stdin(process);
  if (process_poll_exit(process)) return;
  if (process->pid > 0) {
    kill(-process->pid, SIGTERM);
    if (!tk_process_wait_exit(process, 1000)) {
      kill(-process->pid, SIGKILL);
      tk_process_wait_exit(process, 1000);
    }
  }
}

void tk_process_destroy(tk_process_t* process) {
  if (process == NULL) return;
  if (process->started) {
    tk_process_terminate(process);
    process_poll_exit(process);
  }
  if (process->fd_in >= 0) close(process->fd_in);
  if (process->fd_out >= 0) close(process->fd_out);
  process->fd_in = -1;
  process->fd_out = -1;
  if (process->lock != NULL) {
    tk_mutex_destroy(process->lock);
    process->lock = NULL;
  }
  TKMEM_FREE(process);
}

void tk_process_detach(tk_process_t* process) {
  if (process == NULL) return;
  if (process->fd_in >= 0) close(process->fd_in);
  if (process->fd_out >= 0) close(process->fd_out);
  process->fd_in = -1;
  process->fd_out = -1;
  if (process->lock != NULL) {
    tk_mutex_destroy(process->lock);
    process->lock = NULL;
  }
  TKMEM_FREE(process);
}

#endif /*_WIN32*/

ret_t tk_process_run(const char* cwd, char* const* argv, const void* input, uint32_t in_size,
                     str_t* output, int32_t timeout_ms, int32_t* exit_code) {
  tk_process_t* proc = NULL;
  int64_t deadline = -1;
  bool_t timed_out = FALSE;
  bool_t started;
  int32_t code = -1;
  if (exit_code != NULL) *exit_code = -1;
  if (argv == NULL || argv[0] == NULL) return RET_BAD_PARAMS;
  proc = tk_process_create();
  if (proc == NULL) return RET_OOM;
  if (timeout_ms >= 0) deadline = get_time_ms64() + (uint64_t)timeout_ms;
  started = tk_process_start(proc, cwd, argv, NULL, NULL, NULL) == RET_OK ? TRUE : FALSE;
  if (!started) {
    tk_process_destroy(proc);
    return RET_FAIL;
  }
  if (input != NULL && in_size > 0) {
    tk_process_write(proc, input, (int32_t)in_size);
  }
  tk_process_close_stdin(proc);
  while (TRUE) {
    char buf[8192];
    int32_t wait_ms = -1;
    int32_t n;
    if (deadline >= 0) {
      uint64_t now = get_time_ms64();
      if (now >= deadline) {
        timed_out = TRUE;
        break;
      }
      wait_ms = (int32_t)(deadline - now);
    }
    n = process_read_timeout(proc, buf, sizeof(buf), wait_ms);
    if (n == -2) {
      timed_out = TRUE;
      break;
    }
    if (n <= 0) break;
    if (output != NULL) str_append_with_len(output, buf, (uint32_t)n);
  }
  if (!timed_out) {
    if (deadline >= 0) {
      uint64_t now = get_time_ms64();
      int32_t remain = now < deadline ? (int32_t)(deadline - now) : 0;
      if (!tk_process_wait_exit(proc, remain)) timed_out = TRUE;
    } else {
      while (tk_process_is_alive(proc)) {
        tk_process_wait_exit(proc, 20);
      }
    }
  }
  if (timed_out) {
    tk_process_terminate(proc);
  } else {
    tk_process_get_exit_code(proc, &code);
  }
  tk_process_destroy(proc);
  if (exit_code != NULL) *exit_code = code;
  return timed_out ? RET_FAIL : RET_OK;
}
