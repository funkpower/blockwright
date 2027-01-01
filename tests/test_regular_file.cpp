// #453: every reader of a file a user names reads it through one handle
// checked by fstat (bw::readRegular), so a FIFO, device, socket or directory
// at the path is refused at once, naming what it is, and never waited on.

#include "blockwright/font_store.h"
#include "blockwright/library.h"
#include "blockwright/regular_file.h"
#include "blockwright/tdf.h"
#include "fifo_guard.h"
#include "read_file.h"
#include "util.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cstring>
#endif

namespace fs = std::filesystem;

namespace {

fs::path scratch(const std::string& name) {
    const fs::path dir = fs::path(BW_TEST_TMP) / "regular-file" / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    return dir;
}

void put(const fs::path& p, const std::string& bytes) {
    std::ofstream(p, std::ios::binary | std::ios::trunc) << bytes;
}

// "<reason> <kind>: <what>" for readRegular's refusal, or "read: <bytes>".
std::string coreRead(const fs::path& p, std::size_t limit = std::string().max_size()) {
    try {
        return "read: " + bw::readRegular(p, limit);
    } catch (const bw::RegularFileError& e) {
        using R = bw::RegularFileError::Reason;
        const char* reason = e.reason == R::Missing      ? "missing"
                             : e.reason == R::NotRegular ? "not regular"
                             : e.reason == R::TooLarge   ? "too large"
                                                         : "unreadable";
        return std::string(reason) + (e.kind.empty() ? "" : " " + e.kind) + ": " + e.what();
    }
}

} // namespace

TEST_CASE("readRegular reads a regular file and refuses a directory, a missing file and one over its limit",
          "[io]") {
    const fs::path dir = scratch("plain");
    put(dir / "x.ans", "hello");
    CHECK(coreRead(dir / "x.ans") == "read: hello");
    CHECK(coreRead(dir / "x.ans", 5) == "read: hello");
    CHECK(coreRead(dir / "x.ans", 4) == "too large: is larger than 4 bytes");
    CHECK(coreRead(dir / "missing.ans") == "missing: doesn't exist");
    CHECK(coreRead(dir / "x.ans" / "under") == "missing: doesn't exist");
    fs::create_directory(dir / "d.ans");
    CHECK(coreRead(dir / "d.ans") == "not regular a directory: is a directory, not a regular file");
#if defined(__unix__) || defined(__APPLE__)
    // through a link, as before
    fs::create_symlink("x.ans", dir / "link.ans");
    CHECK(coreRead(dir / "link.ans") == "read: hello");
#endif
}

TEST_CASE("readRegular refuses a FIFO, a device and a socket without blocking", "[io]") {
#if defined(__unix__) || defined(__APPLE__)
    const fs::path dir = scratch("special");
    const fs::path fifo = dir / "pipe.ans";
    REQUIRE(::mkfifo(fifo.c_str(), 0600) == 0);
    CHECK(bwtest::within(fifo, [&] { return coreRead(fifo); }) == "not regular a FIFO: is a FIFO, not a regular file");
    CHECK(coreRead("/dev/null") == "not regular a device: is a device, not a regular file");

    const fs::path socket = dir / "sock.ans";
    sockaddr_un address{};
    if (socket.native().size() < sizeof address.sun_path) {
        address.sun_family = AF_UNIX;
        std::memcpy(address.sun_path, socket.c_str(), socket.native().size());
        const int s = ::socket(AF_UNIX, SOCK_STREAM, 0);
        REQUIRE(s >= 0);
        const int bound = ::bind(s, reinterpret_cast<const sockaddr*>(&address), sizeof address);
        ::close(s);
        REQUIRE(bound == 0);
        CHECK(coreRead(socket) == "not regular a socket: is a socket, not a regular file");
    } else {
        WARN("the scratch path is too long for a socket's address; not tried");
    }

    // the Library's wrapper keeps its own words
    CHECK(bwtest::within(fifo, [&] {
              try {
                  bw::library::readRegularFile(fifo);
                  return std::string("read");
              } catch (const bw::library::LibraryError& e) {
                  return std::string(e.what());
              }
          }) == "is not a regular file");
#else
    SKIP("no FIFOs on Windows");
#endif
}
