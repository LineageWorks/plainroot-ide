/* Static stdio peer for testing the installed Codex pane through Bubblewrap.
 * This process never opens a network connection. It accepts synthetic text only.
 */
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void result(long id, const char* body) {
  printf("{\"id\":%ld,\"result\":%s}\n", id, body);
}

static void event(const char* method, const char* params) {
  printf("{\"method\":\"%s\",\"params\":%s}\n", method, params);
}

static void record(const char* action) {
  FILE* log = fopen("/profile/fixture-operations", "a");
  if (!log) exit(EXIT_FAILURE);
  fprintf(log, "%s\n", action);
  fclose(log);
}

int main(void) {
  if (getenv("PLAINROOT_IDE_CODEX_BIN") || getenv("WAYLAND_DISPLAY") ||
      access("/bin/sh", F_OK) == 0 || access("/usr/bin/git", F_OK) == 0)
    return EXIT_FAILURE;
  FILE* probe = fopen("/profile/fixture-host-path", "r");
  char host_path[4096];
  if (!probe || !fgets(host_path, sizeof(host_path), probe)) return EXIT_FAILURE;
  fclose(probe);
  host_path[strcspn(host_path, "\r\n")] = '\0';
  if (*host_path != '/' || access(host_path, F_OK) == 0) return EXIT_FAILURE;
  setvbuf(stdout, NULL, _IOLBF, 0);
  char* line = NULL;
  size_t capacity = 0;
  while (getline(&line, &capacity, stdin) != -1) {
    const char* identity = strstr(line, "\"id\":");
    if (!identity) continue;
    const long id = strtol(identity + 5, NULL, 10);
    if (strstr(line, "\"method\":\"initialize\"")) {
      record("isolated");
      result(id, "{\"userAgent\":\"fixture\",\"codexHome\":\"/profile\"}");
    } else if (strstr(line, "\"method\":\"config/read\"")) {
      result(id, "{\"config\":{\"web_search\":\"disabled\",\"mcp_servers\":{},"
                 "\"features\":{\"apps\":false,\"plugins\":false,\"remote_plugin\":false,\"hooks\":false,"
                 "\"shell_tool\":false,\"view_image\":false,\"multi_agent\":false,\"goals\":false,"
                 "\"memories\":false}}}");
    } else if (strstr(line, "\"method\":\"account/read\"")) {
      result(id, access("/profile/fixture-signed-in", F_OK) == 0
          ? "{\"requiresOpenaiAuth\":true,\"account\":{\"type\":\"chatgpt\"}}"
          : "{\"requiresOpenaiAuth\":true,\"account\":null}");
    } else if (strstr(line, "\"method\":\"account/login/start\"")) {
      record("sign-in");
      result(id, "{\"type\":\"chatgptDeviceCode\",\"loginId\":\"login-1\","
                 "\"verificationUrl\":\"https://auth.openai.com/codex/device\",\"userCode\":\"MOCK-1234\"}");
      sleep(1);
      FILE* signed_in = fopen("/profile/fixture-signed-in", "w");
      if (!signed_in) return EXIT_FAILURE;
      fclose(signed_in);
      event("account/login/completed", "{\"loginId\":\"login-1\",\"success\":true}");
    } else if (strstr(line, "\"method\":\"account/logout\"")) {
      record("sign-out");
      unlink("/profile/fixture-signed-in");
      result(id, "{}");
    } else if (strstr(line, "\"method\":\"thread/start\"")) {
      if (!strstr(line, "\"ephemeral\":true") || !strstr(line, "\"cwd\":\"/empty\"")) return EXIT_FAILURE;
      result(id, "{\"thread\":{\"id\":\"thread-1\",\"ephemeral\":true},"
                 "\"approvalPolicy\":\"never\",\"modelProvider\":\"openai\",\"cwd\":\"/empty\","
                 "\"sandbox\":{\"type\":\"readOnly\",\"networkAccess\":false},\"instructionSources\":[]}");
    } else if (strstr(line, "\"method\":\"turn/start\"")) {
      const int held = strstr(line, "\"text\":\"hold\"") != NULL;
      if (!held && !strstr(line, "\"text\":\"review me\"")) return EXIT_FAILURE;
      record(held ? "send-hold" : "send-review");
      result(id, "{\"turn\":{\"id\":\"turn-1\",\"status\":\"inProgress\",\"items\":[]}}");
      event("item/agentMessage/delta",
            "{\"threadId\":\"thread-1\",\"turnId\":\"turn-1\",\"itemId\":\"item-1\",\"delta\":\"Fixture\"}");
      if (!held) {
        event("item/agentMessage/delta",
              "{\"threadId\":\"thread-1\",\"turnId\":\"turn-1\",\"itemId\":\"item-1\",\"delta\":\" reply\"}");
        event("turn/completed", "{\"threadId\":\"thread-1\",\"turn\":{\"id\":\"turn-1\",\"status\":\"completed\"}}");
      }
    } else if (strstr(line, "\"method\":\"turn/interrupt\"")) {
      if (!strstr(line, "\"turnId\":\"turn-1\"")) return EXIT_FAILURE;
      record("interrupt");
      result(id, "{}");
      event("turn/completed", "{\"threadId\":\"thread-1\",\"turn\":{\"id\":\"turn-1\",\"status\":\"interrupted\"}}");
    } else return EXIT_FAILURE;
  }
  free(line);
  return EXIT_SUCCESS;
}
