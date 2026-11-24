#include "owner_mcp.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace plainroot::ide;

namespace {

struct BindRestricted {};

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

struct Session {
  Session() {
    char pattern[] = "/tmp/plainroot-ide-mcp.XXXXXX";
    const auto* root = mkdtemp(pattern);
    check(root != nullptr, "create private owner endpoint");
    directory = root;
    path = directory / "agent.sock";
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    check(fd >= 0, "open fixture owner socket");
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::strcpy(address.sun_path, path.c_str());
    if (bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
      const int error = errno;
      close(fd);
      rmdir(directory.c_str());
      if (error == EPERM || error == EACCES) throw BindRestricted{};
      throw std::runtime_error(std::strerror(error));
    }
    check(chmod(path.c_str(), 0600) == 0, "make owner endpoint private");
  }
  ~Session() {
    close(fd);
    unlink(path.c_str());
    rmdir(directory.c_str());
  }
  fs::path directory, path;
  int fd = -1;
};

void exercise(const char* peer, const Session& socket, DocumentOwner owner,
              const char* name, const char* mode, OwnerDecision expected) {
  check(setenv("PLAINROOT_TEST_OWNER", name, 1) == 0 && setenv("PLAINROOT_TEST_OWNER_MODE", mode, 1) == 0,
        "select fixture owner and scenario");
  OwnerMcp client;
  check(client.connect(owner, socket.directory, socket.path, {}, peer) == ChannelStatus::ok,
        "negotiate and inspect the selected owner's tools");
  OwnerSelection selection{};
  check(client.read_selection(0, selection) == ChannelStatus::ok && selection.revision == 13 &&
        selection.items.size() == 8 && selection.next == 8 && selection.items[0].name == "Café 1",
        "read a bounded revision and first page");
  OwnerSelection next{};
  check(client.read_selection(*selection.next, next) == ChannelStatus::ok &&
        next.document == selection.document && next.items.size() == 1 && !next.next,
        "read only the next page");
  const auto draft = draft_owner_rename(selection, 0, "Updated");
  check(draft && draft->item.id == 1 && !draft_owner_rename(selection, 0, "Café 1"),
        "freeze the chosen item and revision");
  OwnerDecision status{};
  std::stop_source canceled;
  canceled.request_stop();
  check(client.propose(*draft, status, canceled.get_token()) == ChannelStatus::canceled &&
        client.decision(draft->request, status) == ChannelStatus::rejected,
        "cancel before submission and leave no owner proposal");
  check(client.propose(*draft, status) == ChannelStatus::ok &&
        status == (expected == OwnerDecision::stale ? expected : OwnerDecision::pending),
        "submit typed, versioned proposal for owner review");
  check(client.propose(*draft, status) == ChannelStatus::ok, "retry using the same proposal identity");
  check(client.decision(draft->request, status) == ChannelStatus::ok && status == expected,
        "report the recorded owner decision");
}

}  // namespace

int main(int argc, char** argv) {
  try {
    check(argc == 2, "provide deterministic MCP peer");
    Session socket;
    const auto* peer = argv[1];
    exercise(peer, socket, DocumentOwner::designer, "designer", "accepted", OwnerDecision::accepted);
    exercise(peer, socket, DocumentOwner::modeler, "modeler", "rejected", OwnerDecision::rejected);
    exercise(peer, socket, DocumentOwner::designer, "designer", "stale", OwnerDecision::stale);

    OwnerMcp client;
    setenv("PLAINROOT_TEST_OWNER_MODE", "missing-tool", 1);
    check(client.connect(DocumentOwner::designer, socket.directory, socket.path, {}, peer) ==
          ChannelStatus::ineligible, "require advertised proposal capability");
    setenv("PLAINROOT_TEST_OWNER_MODE", "closed", 1);
    check(client.connect(DocumentOwner::designer, socket.directory, socket.path, {}, peer) == ChannelStatus::ok,
          "initialize owner before fixture closes it");
    OwnerSelection selection{};
    check(client.read_selection(0, selection) == ChannelStatus::closed, "report closed session without a stale page");
    check(chmod(socket.path.c_str(), 0666) == 0, "change fixture socket permissions");
    check(client.connect(DocumentOwner::designer, socket.directory, socket.path, {}, peer) ==
          ChannelStatus::closed, "refuse a non-private endpoint");
  } catch (const BindRestricted&) {
    std::cout << "This environment blocks binding a Unix domain socket.\n";
    return 77;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
