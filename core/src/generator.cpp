#include "blockwright/generator.h"

#include "blockwright/ansi.h"
#include "blockwright/links.h"
#include "blockwright/prefab.h"
#include "blockwright/ramp.h"
#include "blockwright/regular_file.h"
#include "blockwright/selection.h"

#include <QByteArray>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QLocale>
#include <QString>
#include <QTemporaryDir>
#include <QTemporaryFile>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

#ifndef _WIN32
extern char** environ;
#endif

namespace fs = std::filesystem;

namespace bw::generator {
namespace {

[[noreturn]] void fail(const std::string& what) { throw GeneratorError(what); }

std::string utf8(const QString& s) { return s.toStdString(); }

// Whether a command's program is an absolute path (on Windows a drive's,
// C:\…, or a share's, \\server\…), and whether it names a directory at
// all; one that doesn't is looked up on PATH.
bool absoluteProgram(const std::string& program) {
#ifdef _WIN32
    return fs::path(QString::fromStdString(program).toStdWString()).is_absolute();
#else
    return program.starts_with('/');
#endif
}

bool inDirectory(const std::string& program) {
#ifdef _WIN32
    return program.find_first_of("/\\:") != std::string::npos;
#else
    return program.find('/') != std::string::npos;
#endif
}

// A key some object in `json` holds twice, or nothing; `json` is valid JSON.
// QJsonDocument keeps only the last of a repeated key, so repeats are found
// here, in every object at any depth (the rule project.cpp reads manifests
// by).
std::optional<QString> repeatedKey(std::string_view json) {
    std::vector<std::optional<std::set<QString>>> open;  // nullopt: an array
    for (std::size_t i = 0; i < json.size(); ++i) {
        const char c = json[i];
        if (c == '{') {
            open.emplace_back(std::set<QString>{});
        } else if (c == '[') {
            open.emplace_back(std::nullopt);
        } else if ((c == '}' || c == ']') && !open.empty()) {
            open.pop_back();
        } else if (c == '"') {
            const std::size_t start = i;
            for (++i; i < json.size() && json[i] != '"'; ++i)
                if (json[i] == '\\')
                    ++i;
            if (open.empty() || !open.back())
                continue;
            std::size_t j = i + 1;
            while (j < json.size() && (json[j] == ' ' || json[j] == '\t' || json[j] == '\n' || json[j] == '\r'))
                ++j;
            if (j < json.size() && json[j] == ':') {
                const std::string raw = "[" + std::string(json.substr(start, i - start + 1)) + "]";
                const QString key = QJsonDocument::fromJson(QByteArray::fromStdString(raw)).array().at(0).toString();
                if (!open.back()->insert(key).second)
                    return key;
            }
        }
    }
    return std::nullopt;
}

QJsonObject parseObject(std::string_view text, const std::string& what) {
    if (text.size() > project::kMaxJsonBytes)
        fail(what + " is over " + std::to_string(project::kMaxJsonBytes) + " bytes");
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(text.data(), qsizetype(text.size())), &err);
    if (err.error != QJsonParseError::NoError)
        fail(what + " is not JSON: " + utf8(err.errorString()) + " at offset " + std::to_string(err.offset));
    if (!doc.isObject())
        fail(what + " is not a JSON object");
    if (const auto key = repeatedKey(text))
        fail(what + " has the key \"" + utf8(*key) + "\" more than once");
    return doc.object();
}

const Layer& generatorLayer(const project::Project& project, LayerId id) {
    const Layer* l = project.layers.find(id);
    if (!l)
        fail("no layer " + std::to_string(id));
    if (l->props.kind != LayerKind::Generator)
        fail("layer " + std::to_string(id) + " (" + l->props.name + ") is a " +
             std::string(layerKindName(l->props.kind)) + " layer, not a generator");
    return *l;
}

const std::string* file(const project::Project& project, const std::string& path) {
    const auto it = project.files.find(path);
    return it == project.files.end() ? nullptr : &it->second;
}

#ifndef _WIN32
// The process group of the generator running now (its program's pid), 0
// when none is, or kStarting while one is being started; and the same for
// the probe running now (probeCommand), kept apart so a probe never hides
// a generator's group from killRunning.
constexpr pid_t kStarting = -1;
using Slot = std::atomic<pid_t>;
Slot runningSlot{0};
Slot probingSlot{0};
// How many killRunning calls have read a slot and not yet signalled the
// group they read.
std::atomic<int> killers{0};
// Set for good by the first killRunning: no run starts after it.
std::atomic<bool> stopping{false};
static_assert(std::atomic<pid_t>::is_always_lock_free && std::atomic<int>::is_always_lock_free &&
                  std::atomic<bool>::is_always_lock_free,
              "read and written in signal handlers");

// Kills every process in `group`; nothing for 0 or less (kill(0) would be
// this process's own group, kill(-1) every process it may signal).
void killGroup(pid_t group) noexcept {
    if (group > 0) {
        if (testing::killing)
            testing::killing(group);
        ::kill(-group, SIGKILL);
    }
}

// A file descriptor, closed with it.
struct Fd {
    int fd = -1;
    Fd() = default;
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    ~Fd() { close(); }
    // Takes `f`, moved above the standard streams (so putting the child's
    // in place can't overwrite another), closing on exec.
    bool take(int f) noexcept {
        if (f >= 0 && f <= 2) {
            const int above = ::fcntl(f, F_DUPFD_CLOEXEC, 3);
            ::close(f);
            f = above;
        }
        fd = f;
        return f >= 0;
    }
    void close() noexcept {
        if (fd >= 0)
            ::close(fd);
        fd = -1;
    }
};

// A pipe whose ends close on exec, the read end not blocking.
bool outputPipe(Fd& read, Fd& write) {
    int fds[2];
#ifdef __linux__
    if (::pipe2(fds, O_CLOEXEC) != 0)
        return false;
#else
    if (::pipe(fds) != 0)
        return false;
    ::fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    ::fcntl(fds[1], F_SETFD, FD_CLOEXEC);
#endif
    // both taken, whether or not the first is
    const bool tookRead = read.take(fds[0]);
    const bool tookWrite = write.take(fds[1]);
    const bool ok = tookRead && tookWrite;
    return ok && ::fcntl(read.fd, F_SETFL, ::fcntl(read.fd, F_GETFL) | O_NONBLOCK) == 0;
}

// Starts `argv` (argv[0] looked up as posix_spawnp does) in `dir` with
// `in`, `out` and `err` as its standard streams, leading a process group of
// its own, and publishes that group in `slot`; returns its pid,
// the group's id. Every signal is blocked on this thread from before the
// start until the group is published, and a killRunning on another thread
// waits out kStarting, so a signal that comes meanwhile is handled with the
// group known. A killRunning that read the slot before kStarting was
// stored is met from this side: it set `stopping` before that read, and
// this stores kStarting before it reads `stopping` (each sequentially
// consistent), so one of the two sees the other: killRunning sees
// kStarting (and then the group), or this sees `stopping` and starts
// nothing, setting `error` to ECANCELED. The program gets the thread's
// signal mask as it was and SIGPIPE's default action (exec resets what has
// a handler). Returns 0 and sets `error` when it can't start.
pid_t start(Slot& slot, const std::vector<std::string>& argv, const std::string& dir, int in, int out, int err,
            int& error) {
    std::vector<char*> args;
    for (const std::string& a : argv)
        args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    sigset_t all, old, defaults;
    sigfillset(&all);
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, nullptr, &old);
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_init(&actions);
    posix_spawnattr_init(&attr);
    error = posix_spawn_file_actions_adddup2(&actions, in, 0);
    if (!error)
        error = posix_spawn_file_actions_adddup2(&actions, out, 1);
    if (!error)
        error = posix_spawn_file_actions_adddup2(&actions, err, 2);
    if (!error)
        error = posix_spawn_file_actions_addchdir_np(&actions, dir.c_str());
    if (!error)
        error = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK |
                                                    POSIX_SPAWN_SETSIGDEF);
    if (!error)
        error = posix_spawnattr_setpgroup(&attr, 0);
    if (!error)
        error = posix_spawnattr_setsigmask(&attr, &old);
    if (!error)
        error = posix_spawnattr_setsigdefault(&attr, &defaults);
    pid_t pid = 0;
    if (!error) {
        pthread_sigmask(SIG_BLOCK, &all, nullptr);
        slot = kStarting;
        if (stopping.load())
            error = ECANCELED;
        else
            error = posix_spawnp(&pid, args[0], &actions, &attr, args.data(), environ);
        if (!error && testing::started)
            testing::started(pid);
        slot = error ? 0 : pid;
        pthread_sigmask(SIG_SETMASK, &old, nullptr);  // what came meanwhile is handled here
    }
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&actions);
    return error ? 0 : pid;
}

// The running program's process group, from its start to its reap. Its id
// is the program's pid, which no other process can have until the program
// is reaped, so the group is only signalled before the reap: end() kills it
// a last time, retires it (no longer running, and a killRunning that read
// it let finish), and only then reaps the program. Nothing signals that
// number after. Made only for a program that started (`leader` > 0).
class Group {
public:
    Group(Slot& slot, pid_t leader) noexcept : slot_(slot), leader_(leader), reaped_(leader <= 0) {}
    Group(const Group&) = delete;
    Group& operator=(const Group&) = delete;
    ~Group() { end(); }

    void kill() const noexcept {
        if (!reaped_)
            killGroup(leader_);
    }

    // How the program ended, seen without reaping it; nullopt while it runs.
    std::optional<siginfo_t> ended() noexcept {
        siginfo_t info{};
        if (::waitid(P_PID, id_t(leader_), &info, WEXITED | WNOHANG | WNOWAIT) == 0)
            return info.si_pid == leader_ ? std::optional(info) : std::nullopt;
        // reaped by something else, against run's precondition (SIGCHLD
        // ignored since run looked, or a wait for any child): its number is
        // no longer ours
        if (errno == ECHILD) {
            retire();
            reaped_ = true;
            info.si_code = CLD_KILLED;
            return info;
        }
        return std::nullopt;
    }

    void end() noexcept {
        if (reaped_)
            return;
        killGroup(leader_);
        retire();
        while (::waitpid(leader_, nullptr, 0) < 0 && errno == EINTR) {
        }
        reaped_ = true;
        if (testing::reaped)
            testing::reaped(leader_);
    }

private:
    void retire() noexcept {
        pid_t running = leader_;
        slot_.compare_exchange_strong(running, 0);
        while (killers.load() != 0)
            std::this_thread::yield();
    }

    Slot& slot_;
    pid_t leader_;
    bool reaped_;
};

// Whether this process ignores SIGCHLD (SIG_IGN, or SA_NOCLDWAIT), when
// the kernel reaps each child as it exits.
bool sigchldIgnored() noexcept {
    struct sigaction sa {};
    return ::sigaction(SIGCHLD, nullptr, &sa) == 0 && (sa.sa_handler == SIG_IGN || (sa.sa_flags & SA_NOCLDWAIT));
}

#else
// The job object holding the generator running now and everything it
// started, null when none is, or kStarting while one is being started; and
// its program's process id, for the test hooks. The probe running now
// (probeCommand) has a slot of its own, so a probe never hides a
// generator's job from killRunning.
const HANDLE kStarting = INVALID_HANDLE_VALUE;  // never a job's handle
struct Slot {
    std::atomic<HANDLE> job{nullptr};
    std::atomic<pid_t> pid{0};
};
Slot runningSlot, probingSlot;
// How many killRunning calls have read a slot and not yet terminated the
// job they read.
std::atomic<int> killers{0};
// Set for good by the first killRunning: no run starts after it.
std::atomic<bool> stopping{false};
static_assert(std::atomic<HANDLE>::is_always_lock_free && std::atomic<pid_t>::is_always_lock_free &&
                  std::atomic<int>::is_always_lock_free && std::atomic<bool>::is_always_lock_free,
              "read and written in a console control handler");

// Ends every process in `job`, whose program was `pid`; nothing for none.
void killJob(HANDLE job, pid_t pid) noexcept {
    if (job && job != kStarting) {
        if (testing::killing)
            testing::killing(pid);
        ::TerminateJobObject(job, 1);
    }
}

// A handle, closed with it.
struct Handle {
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE x) noexcept : h(x == INVALID_HANDLE_VALUE ? nullptr : x) {}
    Handle(Handle&& o) noexcept : h(std::exchange(o.h, nullptr)) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { close(); }
    void close() noexcept {
        if (h)
            ::CloseHandle(h);
        h = nullptr;
    }
};

std::wstring wide(const std::string& s) { return QString::fromStdString(s).toStdWString(); }

// What Windows says about the error `code`.
std::string windowsError(DWORD code) {
    wchar_t* text = nullptr;
    const DWORD n = ::FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                         FORMAT_MESSAGE_IGNORE_INSERTS,
                                     nullptr, code, 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    const QString s = n ? QString::fromWCharArray(text, qsizetype(n)).trimmed() : QStringLiteral("error %1").arg(code);
    if (text)
        ::LocalFree(text);
    return utf8(s);
}

// `arg` as one word of a command line, quoted as the C runtime and
// CommandLineToArgvW split one.
std::wstring quoted(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos)
        return arg;
    std::wstring q = L"\"";
    for (auto it = arg.begin();; ++it) {
        std::size_t slashes = 0;
        while (it != arg.end() && *it == L'\\') {
            ++it;
            ++slashes;
        }
        if (it == arg.end()) {
            q.append(slashes * 2, L'\\');
            break;
        }
        if (*it == L'"')
            q.append(slashes * 2 + 1, L'\\');
        else
            q.append(slashes, L'\\');
        q.push_back(*it);
    }
    q.push_back(L'"');
    return q;
}

bool endsWithNoCase(const std::wstring& s, std::wstring_view end) {
    return s.size() >= end.size() &&
           QString::fromStdWString(s.substr(s.size() - end.size()))
                   .compare(QString::fromWCharArray(end.data(), qsizetype(end.size())), Qt::CaseInsensitive) == 0;
}

// The program `name` (no directory in it) names on PATH: `name` itself when
// it ends in .exe or .com, otherwise `name` with .exe, then .com, added; in
// the first directory PATH names by an absolute path that holds it. Never
// the working directory (which holds the project's files) nor the one this
// program is in, as CreateProcess's own search would. Empty for none.
std::wstring onPath(const std::wstring& name) {
    if (name.empty() || name.find(L':') != std::wstring::npos)
        return {};
    std::vector<std::wstring> names;
    if (endsWithNoCase(name, L".exe") || endsWithNoCase(name, L".com"))
        names = {name};
    else
        names = {name + L".exe", name + L".com"};
    for (QString dir : qEnvironmentVariable("PATH").split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        dir = dir.trimmed();
        if (dir.size() >= 2 && dir.startsWith(QLatin1Char('"')) && dir.endsWith(QLatin1Char('"')))
            dir = dir.mid(1, dir.size() - 2);
        const fs::path d(dir.toStdWString());
        if (!d.is_absolute())
            continue;
        for (const std::wstring& n : names) {
            const fs::path p = d / n;
            const DWORD a = ::GetFileAttributesW(p.c_str());
            if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY))
                return p.wstring();
        }
    }
    return {};
}

// The running program, in a job of its own that everything it starts
// joins (the job allows no breaking away): however the run ends, the job
// is terminated, so nothing the program started outlives it. The job's
// handle is closed only once it is retired (no longer running, and a
// killRunning that read it let finish), so nothing terminates a closed
// handle.
class Job {
public:
    Job(Slot& slot, Handle job, Handle process, pid_t pid) noexcept
        : slot_(slot), job_(std::move(job)), process_(std::move(process)), pid_(pid) {}
    Job(const Job&) = delete;
    Job& operator=(const Job&) = delete;
    ~Job() { end(); }

    HANDLE process() const noexcept { return process_.h; }
    bool ended() const noexcept { return ::WaitForSingleObject(process_.h, 0) == WAIT_OBJECT_0; }
    DWORD exitCode() const noexcept {
        DWORD code = 0;
        ::GetExitCodeProcess(process_.h, &code);
        return code;
    }

    // Terminates the job and waits until nothing in it runs, so no process
    // that could write to the run's pipes is left.
    void end() noexcept {
        if (done_)
            return;
        killJob(job_.h, pid_);
        retire();
        ::WaitForSingleObject(process_.h, INFINITE);
        for (int i = 0; i < 500; ++i) {
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
            if (!::QueryInformationJobObject(job_.h, JobObjectBasicAccountingInformation, &info, sizeof info,
                                             nullptr) ||
                info.ActiveProcesses == 0)
                break;
            ::Sleep(10);
        }
        job_.close();
        done_ = true;
        if (testing::reaped)
            testing::reaped(pid_);
    }

private:
    void retire() noexcept {
        HANDLE running = job_.h;
        slot_.job.compare_exchange_strong(running, nullptr);
        while (killers.load() != 0)
            std::this_thread::yield();
    }

    Slot& slot_;
    Handle job_;
    Handle process_;
    pid_t pid_;
    bool done_ = false;
};

// Starts `program` (a full path) with `argv` as its command line in `dir`,
// with `in`, `out` and `err` as its standard streams and no other handle
// of this process, suspended, puts it in a new job, publishes the job in
// `slot`, and lets it run. A killRunning that read the slot
// before kStarting was stored is met as on POSIX: one of the two sees the
// other, and this starts nothing and sets `cancelled` when it sees it.
// Sets `started`, or `error` when it can't start.
void start(Slot& slot, const std::wstring& program, const std::vector<std::string>& argv, const std::wstring& dir,
           HANDLE in, HANDLE out, HANDLE err, std::optional<Job>& started, std::string& error, bool& cancelled) {
    Handle job(::CreateJobObjectW(nullptr, nullptr));
    if (!job.h) {
        error = windowsError(::GetLastError());
        return;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    HANDLE handles[] = {in, out, err};
    SIZE_T size = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> list(size);
    const auto attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(list.data());
    bool ok = ::SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof limits) &&
              ::InitializeProcThreadAttributeList(attrs, 1, 0, &size);
    if (!ok) {
        error = windowsError(::GetLastError());
        return;
    }
    struct DeleteList {
        LPPROC_THREAD_ATTRIBUTE_LIST l;
        ~DeleteList() { ::DeleteProcThreadAttributeList(l); }
    } deleteList{attrs};
    for (HANDLE h : handles)
        ok = ok && ::SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    ok = ok && ::UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof handles,
                                           nullptr, nullptr);
    if (!ok) {
        error = windowsError(::GetLastError());
        return;
    }
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in;
    si.StartupInfo.hStdOutput = out;
    si.StartupInfo.hStdError = err;
    si.lpAttributeList = attrs;
    std::wstring line;
    for (const std::string& a : argv)
        line += (line.empty() ? L"" : L" ") + quoted(wide(a));
    PROCESS_INFORMATION pi{};
    slot.job = kStarting;
    if (stopping.load()) {
        slot.job = nullptr;
        cancelled = true;
        return;
    }
    if (!::CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE,
                          CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT |
                              EXTENDED_STARTUPINFO_PRESENT,
                          nullptr, dir.c_str(), &si.StartupInfo, &pi)) {
        error = windowsError(::GetLastError());
        slot.job = nullptr;
        return;
    }
    Handle process(pi.hProcess), thread(pi.hThread);
    if (!::AssignProcessToJobObject(job.h, process.h)) {
        error = windowsError(::GetLastError());
        ::TerminateProcess(process.h, 1);
        ::WaitForSingleObject(process.h, INFINITE);
        slot.job = nullptr;
        return;
    }
    const pid_t pid = pid_t(pi.dwProcessId);
    if (testing::started)
        testing::started(pid);
    slot.pid = pid;
    slot.job = job.h;
    started.emplace(slot, std::move(job), std::move(process), pid);
    ::ResumeThread(thread.h);
}
#endif

// The last `n` bytes of `s`, from a line start where there is one.
std::string tail(const QByteArray& s, qsizetype n) {
    QByteArray t = s.size() > n ? s.right(n) : s;
    if (s.size() > n)
        if (const qsizetype nl = t.indexOf('\n'); nl >= 0)
            t = t.mid(nl + 1);
    return t.trimmed().toStdString();
}

// `text` with the directory a program ran in, whether written as given,
// with its links resolved or with native separators, replaced: a path in it
// becomes `./name` and the directory itself `<generator dir>`. The temporary
// directory's random path is not one the reader has (and would carry TMPDIR
// into a log), while the rest of a path names their own file.
std::string hideRunDir(std::string text, const std::string& dir) {
    std::vector<std::string> forms;
    const auto addForm = [&](const QString& d) {
        for (QString f : {d, QDir::toNativeSeparators(d)}) {
            while (f.size() > 1 && (f.endsWith(u'/') || f.endsWith(u'\\')))
                f.chop(1);
            if (std::string s = utf8(f); s.size() > 1 && std::find(forms.begin(), forms.end(), s) == forms.end())
                forms.push_back(std::move(s));
        }
    };
    const QString given = QString::fromStdString(dir);
    addForm(given);
    addForm(QFileInfo(given).canonicalFilePath());
    // the longest first, so a form that holds another goes whole
    std::sort(forms.begin(), forms.end(), [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
    const auto nameChar = [&](std::size_t i) {
        const unsigned char c = i < text.size() ? static_cast<unsigned char>(text[i]) : ' ';
        return std::isalnum(c) || c == '_' || c == '-';
    };
    for (const std::string& f : forms)
        for (std::size_t at = text.find(f); at != std::string::npos; at = text.find(f, at)) {
            const std::size_t end = at + f.size();
            const char next = end < text.size() ? text[end] : ' ';
            // a longer name (`<dir>2`, `<dir>.bak`) is another path
            if (nameChar(end) || (next == '.' && nameChar(end + 1))) {
                at = end;
                continue;
            }
            const std::string_view to = next == '/' || next == '\\' ? "." : "<generator dir>";
            text.replace(at, f.size(), to);
            at += to.size();
        }
    return text;
}

} // namespace

std::string directory(LayerId id) { return "scripts/" + std::to_string(id) + "/"; }

void testing::allowRuns() noexcept { stopping = false; }

#ifndef _WIN32
void killRunning() noexcept {
    ++killers;
    stopping = true;  // before the slots are read (start)
    Slot* const each[] = {&runningSlot, &probingSlot};
    for (Slot* slot : each) {
        pid_t group;
        // a run starting on another thread, with every signal blocked
        // there, publishes its group in a moment
        while ((group = slot->load()) == kStarting) {
        }
        killGroup(group);
    }
    --killers;
}
#else
void killRunning() noexcept {
    ++killers;
    stopping = true;  // before the slots are read (start)
    Slot* const each[] = {&runningSlot, &probingSlot};
    for (Slot* slot : each) {
        HANDLE job;
        // a run starting on another thread publishes its job in a moment
        while ((job = slot->job.load()) == kStarting) {
        }
        killJob(job, slot->pid.load());
    }
    --killers;
}
#endif

namespace {

constexpr std::pair<ParamType, std::string_view> kParamTypes[] = {
    {ParamType::Integer, "integer"}, {ParamType::Number, "number"}, {ParamType::Boolean, "boolean"},
    {ParamType::Colour, "colour"},   {ParamType::Ramp, "ramp"},     {ParamType::Text, "text"},
};

bool whole(double d) { return std::isfinite(d) && d == std::floor(d); }

// An integer param's values: what a 32-bit field (the app's form) holds.
constexpr double kIntegerMin = double(std::numeric_limits<std::int32_t>::min());
constexpr double kIntegerMax = double(std::numeric_limits<std::int32_t>::max());
bool integer(double d) { return whole(d) && d >= kIntegerMin && d <= kIntegerMax; }

// A number param's values: what the form's number field holds, -1e12 to
// 1e12 to six decimal places (written with six and read back unchanged).
constexpr double kNumberLimit = 1e12;
bool inNumberRange(double d) { return std::isfinite(d) && std::abs(d) <= kNumberLimit; }
bool sixPlaces(double d) { return QByteArray::number(d, 'f', 6).toDouble() == d; }
bool formNumber(double d) { return inNumberRange(d) && sixPlaces(d); }

std::string number(double d) {
    const QByteArray b = QByteArray::number(d, 'g', QLocale::FloatingPointShortest);
    return std::string(b.constData(), std::size_t(b.size()));
}

// A JSON value as a value of `type`, or nothing for one of another kind.
std::optional<ParamValue> fromJson(ParamType type, const QJsonValue& v) {
    switch (type) {
    case ParamType::Boolean:
        if (v.isBool())
            return v.toBool();
        break;
    case ParamType::Integer:
    case ParamType::Number:
    case ParamType::Colour:
        if (v.isDouble())
            return v.toDouble();
        break;
    case ParamType::Ramp:
    case ParamType::Text:
        if (v.isString())
            return utf8(v.toString());
        break;
    }
    return std::nullopt;
}

QJsonValue toJson(ParamType type, const ParamValue& value) {
    if (const bool* b = std::get_if<bool>(&value))
        return *b;
    // written as an integer only when it is one that converts exactly
    if (const double* d = std::get_if<double>(&value))
        return type != ParamType::Number && whole(*d) && std::abs(*d) <= 9007199254740992.0 ? QJsonValue(qint64(*d))
                                                                                            : QJsonValue(*d);
    return QString::fromStdString(std::get<std::string>(value));
}

Param parseParam(const QJsonValue& entry, std::size_t index) {
    const std::string at = "\"params\" entry " + std::to_string(index + 1);
    if (!entry.isObject())
        fail(at + " is not an object");
    const QJsonObject o = entry.toObject();
    Param p;
    const QJsonValue name = o.value(QLatin1String("name"));
    if (!name.isString() || name.toString().isEmpty() || name.toString().contains(QChar(0)))
        fail(at + ": \"name\" is not a non-empty string");
    p.name = utf8(name.toString());
    const std::string what = "parameter \"" + p.name + "\"";
    const QJsonValue type = o.value(QLatin1String("type"));
    const auto known = std::find_if(std::begin(kParamTypes), std::end(kParamTypes), [&](const auto& t) {
        return type.isString() && utf8(type.toString()) == t.second;
    });
    if (known == std::end(kParamTypes))
        fail(what + ": \"type\" is not one of integer, number, boolean, colour, ramp, text");
    p.type = known->first;
    const QJsonValue label = o.value(QLatin1String("label"));
    if (!label.isUndefined()) {
        if (!label.isString())
            fail(what + ": \"label\" is not a string");
        p.label = utf8(label.toString());
    }
    const bool numeric = p.type == ParamType::Integer || p.type == ParamType::Number;
    const auto bound = [&](const char* key, std::optional<double>& into) {
        const QJsonValue v = o.value(QLatin1String(key));
        if (v.isUndefined())
            return;
        if (!numeric)
            fail(what + ": \"" + key + "\" is only for an integer or a number");
        if (!v.isDouble() || !(p.type == ParamType::Integer ? integer(v.toDouble()) : formNumber(v.toDouble())))
            fail(what + ": \"" + key + "\" is not " +
                 (p.type == ParamType::Integer ? "a whole number from -2147483648 to 2147483647"
                                               : "a number from -1e+12 to 1e+12 with at most six decimal places"));
        into = v.toDouble();
    };
    bound("min", p.min);
    bound("max", p.max);
    if (p.min && p.max && *p.min > *p.max)
        fail(what + ": \"min\" is more than \"max\"");
    const QJsonValue step = o.value(QLatin1String("step"));
    if (!step.isUndefined()) {
        if (p.type != ParamType::Number)
            fail(what + ": \"step\" is only for a number");
        if (!step.isDouble() || !formNumber(step.toDouble()) || step.toDouble() <= 0)
            fail(what + ": \"step\" is not a number above 0, up to 1e+12 with at most six decimal places");
        p.step = step.toDouble();
    }
    const QJsonValue def = o.value(QLatin1String("default"));
    if (def.isUndefined()) {
        switch (p.type) {
        case ParamType::Integer:
        case ParamType::Number:
            p.defaultValue = p.min ? *p.min : (p.max && *p.max < 0 ? *p.max : 0.0);
            break;
        case ParamType::Boolean: p.defaultValue = false; break;
        case ParamType::Colour: p.defaultValue = 7.0; break;
        case ParamType::Ramp: p.defaultValue = namedRamps().front().name; break;
        case ParamType::Text: p.defaultValue = std::string(); break;
        }
    } else {
        const std::optional<ParamValue> v = fromJson(p.type, def);
        if (!v)
            fail(what + ": \"default\" is not of the type " + std::string(paramTypeName(p.type)));
        if (const std::string problem = paramProblem(p, *v); !problem.empty())
            fail(what + ": \"default\" " + problem);
        p.defaultValue = *v;
    }
    return p;
}

// params.json's object, or an empty one for none.
QJsonObject paramsObject(std::string_view json) {
    return json.empty() ? QJsonObject{} : parseObject(json, std::string(kParamsFile));
}

} // namespace

std::string_view paramTypeName(ParamType type) {
    for (const auto& [t, name] : kParamTypes)
        if (t == type)
            return name;
    return {};
}

std::string paramProblem(const Param& param, const ParamValue& value) {
    const std::string kind(paramTypeName(param.type));
    switch (param.type) {
    case ParamType::Boolean:
        return std::holds_alternative<bool>(value) ? std::string() : "is not a boolean";
    case ParamType::Ramp: {
        const std::string* s = std::get_if<std::string>(&value);
        return !s ? "is not a ramp's name" : findRamp(*s) ? std::string() : "\"" + *s + "\" is not a named ramp";
    }
    case ParamType::Text:
        return std::holds_alternative<std::string>(value) ? std::string() : "is not text";
    case ParamType::Colour: {
        const double* d = std::get_if<double>(&value);
        return d && whole(*d) && *d >= 0 && *d <= 15 ? std::string()
                                                     : "is not a palette colour, a whole number from 0 to 15";
    }
    case ParamType::Integer:
    case ParamType::Number: {
        const double* d = std::get_if<double>(&value);
        if (!d || !std::isfinite(*d))
            return "is not a number";
        if (param.type == ParamType::Integer && !whole(*d))
            return "is not a whole number";
        if (param.type == ParamType::Integer && !integer(*d))
            return "is outside an integer's range, -2147483648 to 2147483647";
        if (param.type == ParamType::Number && !inNumberRange(*d))
            return "is outside a number's range, -1e+12 to 1e+12";
        if (param.type == ParamType::Number && !sixPlaces(*d))
            return "has more than six decimal places";
        if (param.min && *d < *param.min)
            return "is below the minimum, " + number(*param.min);
        if (param.max && *d > *param.max)
            return "is above the maximum, " + number(*param.max);
        return {};
    }
    }
    return "is not a " + kind;
}

Spec parseSpec(std::string_view json) {
    const std::string what(kSpecFile);
    const QJsonObject o = parseObject(json, what);
    Spec spec;
    const QJsonValue command = o.value(QLatin1String("command"));
    if (!command.isArray() || command.toArray().isEmpty())
        fail(what + ": \"command\" is not a list of the program and its arguments");
    for (const QJsonValue& v : command.toArray()) {
        if (!v.isString() || v.toString().isEmpty() || v.toString().contains(QChar(0)))
            fail(what + ": \"command\" holds something other than a word (a non-empty string)");
        spec.command.push_back(utf8(v.toString()));
    }
    const QJsonValue key = o.value(QLatin1String("key"));
    if (!key.isUndefined() && !key.isNull()) {
        const double d = key.toDouble(std::nan(""));
        if (!key.isDouble() || d != std::floor(d) || d < 0 || d > 15)
            fail(what + ": \"key\" is not a palette colour, a whole number from 0 to 15");
        spec.key = std::uint8_t(d);
    }
    const QJsonValue params = o.value(QLatin1String("params"));
    if (!params.isUndefined()) {
        if (!params.isArray())
            fail(what + ": \"params\" is not a list of parameters");
        std::set<std::string> names;
        const QJsonArray list = params.toArray();
        for (qsizetype i = 0; i < list.size(); ++i) {
            try {
                spec.params.push_back(parseParam(list.at(i), std::size_t(i)));
            } catch (const GeneratorError& e) {
                fail(what + ": " + e.what());
            }
            if (!names.insert(spec.params.back().name).second)
                fail(what + ": \"params\" declares \"" + spec.params.back().name + "\" more than once");
        }
    }
    return spec;
}

std::string specJson(const Spec& spec) {
    QJsonArray command;
    for (const std::string& w : spec.command)
        command.append(QString::fromStdString(w));
    QJsonObject o{{QStringLiteral("command"), command}};
    if (spec.key)
        o.insert(QStringLiteral("key"), int(*spec.key));
    if (!spec.params.empty()) {
        QJsonArray params;
        for (const Param& p : spec.params) {
            QJsonObject e{{QStringLiteral("name"), QString::fromStdString(p.name)},
                          {QStringLiteral("type"), QString::fromStdString(std::string(paramTypeName(p.type)))},
                          {QStringLiteral("default"), toJson(p.type, p.defaultValue)}};
            if (!p.label.empty())
                e.insert(QStringLiteral("label"), QString::fromStdString(p.label));
            if (p.min)
                e.insert(QStringLiteral("min"), toJson(p.type, *p.min));
            if (p.max)
                e.insert(QStringLiteral("max"), toJson(p.type, *p.max));
            if (p.step)
                e.insert(QStringLiteral("step"), *p.step);
            params.append(e);
        }
        o.insert(QStringLiteral("params"), params);
    }
    const QByteArray b = QJsonDocument(o).toJson(QJsonDocument::Indented);
    return std::string(b.constData(), std::size_t(b.size()));
}

std::vector<LayerId> generatorLayers(const LayerStack& stack) {
    std::vector<LayerId> ids;
    for (const Layer& l : stack.layers())
        if (l.props.kind == LayerKind::Generator)
            ids.push_back(l.props.id);
    return ids;
}

Spec layerSpec(const project::Project& project, LayerId id) {
    const Layer& l = generatorLayer(project, id);
    const std::string path = directory(id) + std::string(kSpecFile);
    const std::string* json = file(project, path);
    if (!json)
        fail("layer " + std::to_string(id) + " (" + l.props.name + ") has no " + path);
    try {
        return parseSpec(*json);
    } catch (const GeneratorError& e) {
        fail(directory(id) + e.what());
    }
}

std::map<std::string, ParamValue> paramValues(const Spec& spec, std::string_view paramsJson) {
    const QJsonObject o = paramsObject(paramsJson);
    std::map<std::string, ParamValue> values;
    for (const Param& p : spec.params) {
        const std::optional<ParamValue> v = fromJson(p.type, o.value(QString::fromStdString(p.name)));
        values[p.name] = v && paramProblem(p, *v).empty() ? *v : p.defaultValue;
    }
    return values;
}

std::map<std::string, ParamValue> checkedParams(const Spec& spec, std::string_view paramsJson) {
    const QJsonObject o = paramsObject(paramsJson);
    std::map<std::string, ParamValue> values;
    for (const Param& p : spec.params) {
        const QString key = QString::fromStdString(p.name);
        if (!o.contains(key)) {
            values[p.name] = p.defaultValue;
            continue;
        }
        const std::optional<ParamValue> v = fromJson(p.type, o.value(key));
        const std::string problem =
            v ? paramProblem(p, *v) : "is not of the type " + std::string(paramTypeName(p.type));
        if (!problem.empty())
            fail("parameter \"" + p.name + "\" " + problem);
        values[p.name] = *v;
    }
    return values;
}

namespace {

std::mutex bundledCliMutex;
fs::path bundledCliPath;

// A path as the UTF-8 text execute takes a program's path as.
std::string utf8Path(const fs::path& p) {
#ifdef _WIN32
    return QString::fromStdWString(p.wstring()).toStdString();
#else
    return p.string();
#endif
}

} // namespace

void setBundledCli(const fs::path& cli) {
    const std::lock_guard lock(bundledCliMutex);
    bundledCliPath = cli;
}

fs::path bundledCli() {
    const std::lock_guard lock(bundledCliMutex);
    return bundledCliPath;
}

fs::path shippedCli(const fs::path& binDir) {
#ifdef _WIN32
    const fs::path name = L"blockwright-cli.exe";
#else
    const fs::path name = "blockwright-cli";
#endif
    for (const fs::path& p : {binDir / name, binDir.parent_path() / "cli" / name}) {
        std::error_code ec;
        if (!binDir.empty() && fs::is_regular_file(p, ec))
            return p.lexically_normal();
    }
    return {};
}

bool runsBundledPrefab(const Spec& spec) {
    return prefab::isPrefabCommand(spec.command) && !bundledCli().empty();
}

std::string withParam(const Spec& spec, std::string_view paramsJson, const std::string& name,
                      const ParamValue& value) {
    const auto declared = std::find_if(spec.params.begin(), spec.params.end(),
                                       [&](const Param& p) { return p.name == name; });
    if (declared == spec.params.end())
        fail("the generator declares no parameter \"" + name + "\"");
    if (const std::string problem = paramProblem(*declared, value); !problem.empty())
        fail("parameter \"" + name + "\": the value " + problem);
    QJsonObject o = paramsObject(paramsJson);
    std::map<std::string, ParamValue> values = paramValues(spec, paramsJson);
    values[name] = value;
    for (const Param& p : spec.params)
        o.insert(QString::fromStdString(p.name), toJson(p.type, values.at(p.name)));
    const QByteArray b = QJsonDocument(o).toJson(QJsonDocument::Indented);
    return std::string(b.constData(), std::size_t(b.size()));
}

std::string input(const project::Project& project, const Layer& layer) {
    QJsonObject params;
    const std::string path = directory(layer.props.id) + std::string(kParamsFile);
    if (const std::string* json = file(project, path))
        params = parseObject(*json, path);
    if (const std::string* json = file(project, directory(layer.props.id) + std::string(kSpecFile))) {
        Spec spec;
        try {
            spec = parseSpec(*json);
        } catch (const GeneratorError& e) {
            fail(directory(layer.props.id) + e.what());
        }
        for (const Param& p : spec.params) {
            const QString key = QString::fromStdString(p.name);
            if (!params.contains(key)) {
                params.insert(key, toJson(p.type, p.defaultValue));
                continue;
            }
            const std::optional<ParamValue> v = fromJson(p.type, params.value(key));
            const std::string problem =
                v ? paramProblem(p, *v) : "is not of the type " + std::string(paramTypeName(p.type));
            if (!problem.empty())
                fail(path + ": \"" + p.name + "\" " + problem);
        }
    }
    const LayerStack& s = project.layers;
    const QJsonObject o{
        {QStringLiteral("canvas"),
         QJsonObject{{QStringLiteral("width"), s.width()},
                     {QStringLiteral("height"), s.height()},
                     {QStringLiteral("ice"), project.ice}}},
        {QStringLiteral("layer"),
         QJsonObject{{QStringLiteral("id"), qint64(layer.props.id)},
                     {QStringLiteral("name"), QString::fromStdString(layer.props.name)},
                     {QStringLiteral("x"), layer.props.x},
                     {QStringLiteral("y"), layer.props.y},
                     {QStringLiteral("width"), layer.width()},
                     {QStringLiteral("height"), layer.height()}}},
        {QStringLiteral("params"), params},
    };
    const QByteArray b = QJsonDocument(o).toJson(QJsonDocument::Compact);
    return std::string(b.constData(), std::size_t(b.size())) + "\n";
}

Canvas cellsFromOutput(std::string_view ans, int width, std::optional<std::uint8_t> key) {
    ParseOptions opts;
    opts.defaultWidth = std::clamp(width, 1, kMaxColumns);
    opts.encoding = TextEncoding::Cp437;  // a generator writes CP437 (PLAN §7)
    AnsiDocument doc;
    try {
        doc = parseAnsi(ans, opts);
    } catch (const AnsiError& e) {
        fail(std::string("the output is not an .ans: ") + e.what());
    }
    openAsEditor(doc);
    if (key)
        for (int y = 0; y < doc.canvas.height(); ++y)
            for (int x = 0; x < doc.canvas.width(); ++x) {
                Cell& c = doc.canvas.at(x, y);
                const Cell shown = iceCell(c, doc.ice);
                if (blankGlyph(shown.ch) && !(shown.attrs & attr::Blink) && shown.bg.isIndexed() &&
                    shown.bg.index == *key)
                    c = transparentCell();
            }
    return std::move(doc.canvas);
}

namespace {

#ifndef _WIN32
// Runs `argv` in `dir` with `stdinData` on stdin and returns what it wrote
// to stdout; `program` names it in messages, `name` leads them. The group,
// the deadline, the cap and the errors are run's.
// Checked before anything starts: once the program has been reaped by the
// kernel its group's id is free for reuse, so the run could no longer kill
// what the program left running.
void refuseIgnoredSigchld(const std::string& name) {
    if (sigchldIgnored())
        fail(name + ": not run: SIGCHLD is ignored in this process (SIG_IGN or SA_NOCLDWAIT), so the program "
                    "would be reaped as it exits and what it left running could not be stopped");
}

std::string execute(Slot& slot, const std::vector<std::string>& argv, const std::string& dir,
                    std::string_view stdinData, const std::string& name, const std::string& program,
                    const RunOptions& options) {
    refuseIgnoredSigchld(name);

    // stdin is a file holding the input, so a program that doesn't read it
    // can't stall the run, and nothing is written to a pipe it has closed.
    QTemporaryFile inFile;
    if (!inFile.open() || inFile.write(stdinData.data(), qint64(stdinData.size())) != qint64(stdinData.size()) ||
        !inFile.flush())
        fail(name + ": could not write the generator's input: " + utf8(inFile.errorString()));
    Fd in, outR, outW, errR, errW;
    if (!in.take(::open(QFile::encodeName(inFile.fileName()).constData(), O_RDONLY | O_CLOEXEC)) ||
        !outputPipe(outR, outW) || !outputPipe(errR, errW))
        fail(name + ": could not set up the run: " + std::strerror(errno));

    // The program leads a process group of its own, which everything it
    // starts joins unless it leaves on purpose (setsid, setpgid): however the
    // run ends, the group is killed, so nothing it started outlives it.
    //
    // Output is read as it arrives, at most one buffer from each pipe
    // between looks at the clock and at the program, so the cap and the
    // deadline hold against a flood and what is held stays near the cap.
    int error = 0;
    const pid_t leader = start(slot, argv, dir, in.fd, outW.fd, errW.fd, error);
    if (error == ECANCELED)
        fail(name + ": not run: generators are being stopped");
    if (error)
        fail(name + ": could not run " + program + ": " + std::strerror(error));
    Group group(slot, leader);
    in.close();
    outW.close();
    errW.close();
    const QDeadlineTimer deadline(options.timeout);
    QByteArray out, err;
    std::string stopped;  // why the group was killed
    std::vector<char> buf(64 * 1024);
    // Takes what one read of `fd` gives; false once it gives nothing now.
    const auto take = [&](Fd& fd) {
        if (fd.fd < 0)
            return false;
        const ssize_t n = ::read(fd.fd, buf.data(), buf.size());
        if (n <= 0) {
            if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
                fd.close();
            return false;
        }
        if (&fd == &errR) {
            err.append(buf.data(), n);
            if (err.size() > 8192)
                err = err.right(4096);
        } else if (std::size_t(out.size()) + std::size_t(n) > kMaxOutputBytes) {
            stopped = program + " wrote more than " + std::to_string(kMaxOutputBytes) + " bytes; stopped";
        } else {
            out.append(buf.data(), n);
        }
        return true;
    };
    std::optional<siginfo_t> ended;
    while (stopped.empty() && !(ended = group.ended())) {
        if (deadline.hasExpired()) {
            stopped = program + " took longer than " + std::to_string(options.timeout.count()) + " ms; stopped";
            break;
        }
        pollfd fds[2];
        nfds_t n = 0;
        for (const Fd* f : {&outR, &errR})
            if (f->fd >= 0)
                fds[n++] = pollfd{f->fd, POLLIN, 0};
        ::poll(fds, n, int(std::clamp<qint64>(deadline.remainingTime(), 1, 50)));
        take(outR);
        take(errR);
    }
    if (!stopped.empty())
        fail(name + ": " + stopped);  // ~Group kills the group
    // What it left running ends with it; what was written by then is read.
    group.end();
    while (stopped.empty() && take(outR)) {
    }
    while (take(errR)) {
    }
    if (!stopped.empty())
        fail(name + ": " + stopped);
    const std::string said = hideRunDir(tail(err, 2000), dir);
    const std::string stderrNote = said.empty() ? "" : ":\n" + said;
    if (ended->si_code != CLD_EXITED)
        fail(name + ": " + program + " crashed" + stderrNote);
    if (ended->si_status != 0)
        fail(name + ": " + program + " exited with status " + std::to_string(ended->si_status) + stderrNote);
    return out.toStdString();
}
#else
// Windows reaps nothing behind the run's back: a process handle keeps the
// program's exit code and its id until the run closes it.
void refuseIgnoredSigchld(const std::string&) {}

std::string execute(Slot& slot, const std::vector<std::string>& argv, const std::string& dir,
                    std::string_view stdinData, const std::string& name, const std::string& program,
                    const RunOptions& options) {
    // the program: a full path as given, or looked up on PATH (onPath)
    const std::wstring first = wide(argv[0]);
    std::wstring path;
    if (fs::path(first).is_absolute())
        path = first;
    else if (first.find_first_of(L"/\\") == std::wstring::npos)
        path = onPath(first);
    if (path.empty())
        fail(name + ": could not run " + program + ": no such program (an .exe or .com) on PATH");

    QTemporaryFile inFile;
    if (!inFile.open() || inFile.write(stdinData.data(), qint64(stdinData.size())) != qint64(stdinData.size()) ||
        !inFile.flush())
        fail(name + ": could not write the generator's input: " + utf8(inFile.errorString()));
    // opened again, so the program reads it from the start
    Handle in(::CreateFileW(QDir::toNativeSeparators(inFile.fileName()).toStdWString().c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, nullptr));
    Handle outR, outW, errR, errW;
    if (!in.h || !::CreatePipe(&outR.h, &outW.h, nullptr, 64 * 1024) ||
        !::CreatePipe(&errR.h, &errW.h, nullptr, 64 * 1024))
        fail(name + ": could not set up the run: " + windowsError(::GetLastError()));

    std::string error;
    bool cancelled = false;
    std::optional<Job> job;
    start(slot, path, argv, QDir::toNativeSeparators(QString::fromStdString(dir)).toStdWString(), in.h, outW.h, errW.h, job,
          error, cancelled);
    if (cancelled)
        fail(name + ": not run: generators are being stopped");
    if (!job)
        fail(name + ": could not run " + program + ": " + error);
    in.close();
    outW.close();
    errW.close();
    const QDeadlineTimer deadline(options.timeout);
    QByteArray out, err;
    std::string stopped;  // why the job was terminated
    std::vector<char> buf(64 * 1024);
    // Takes what `pipe` holds now, up to one buffer; false once it holds
    // nothing now or is closed.
    const auto take = [&](Handle& pipe) {
        if (!pipe.h)
            return false;
        DWORD avail = 0;
        if (!::PeekNamedPipe(pipe.h, nullptr, 0, nullptr, &avail, nullptr)) {
            pipe.close();
            return false;
        }
        if (avail == 0)
            return false;
        DWORD n = 0;
        if (!::ReadFile(pipe.h, buf.data(), std::min<DWORD>(avail, DWORD(buf.size())), &n, nullptr) || n == 0) {
            pipe.close();
            return false;
        }
        if (&pipe == &errR) {
            err.append(buf.data(), qsizetype(n));
            if (err.size() > 8192)
                err = err.right(4096);
        } else if (std::size_t(out.size()) + std::size_t(n) > kMaxOutputBytes) {
            stopped = program + " wrote more than " + std::to_string(kMaxOutputBytes) + " bytes; stopped";
        } else {
            out.append(buf.data(), qsizetype(n));
        }
        return true;
    };
    bool ended = false;
    while (stopped.empty() && !(ended = job->ended())) {
        if (deadline.hasExpired()) {
            stopped = program + " took longer than " + std::to_string(options.timeout.count()) + " ms; stopped";
            break;
        }
        const bool tookOut = take(outR);  // both pipes, every pass
        const bool tookErr = take(errR);
        if (!tookOut && !tookErr)
            ::WaitForSingleObject(job->process(), DWORD(std::clamp<qint64>(deadline.remainingTime(), 1, 10)));
    }
    if (!stopped.empty())
        fail(name + ": " + stopped);  // ~Job terminates the job
    // What it left running ends with it; what was written by then is read.
    const DWORD code = job->exitCode();
    job->end();
    while (stopped.empty() && take(outR)) {
    }
    while (take(errR)) {
    }
    if (!stopped.empty())
        fail(name + ": " + stopped);
    const std::string said = hideRunDir(tail(err, 2000), dir);
    const std::string stderrNote = said.empty() ? "" : ":\n" + said;
    // an exception's NTSTATUS (0xC…), as an access violation leaves
    if ((code & 0xC0000000u) == 0xC0000000u)
        fail(name + ": " + program + " crashed" + stderrNote);
    if (code != 0)
        fail(name + ": " + program + " exited with status " + std::to_string(code) + stderrNote);
    return out.toStdString();
}
#endif

} // namespace

Canvas run(const project::Project& project, LayerId id, const RunOptions& options) {
    const Layer& layer = generatorLayer(project, id);
    const Spec spec = layerSpec(project, id);
    const std::string stdinJson = input(project, layer);
    const std::string name = "layer " + std::to_string(id) + " (" + layer.props.name + ")";
    refuseIgnoredSigchld(name);

    QTemporaryDir tmp;
    if (!tmp.isValid())
        fail(name + ": no temporary directory to run the generator in: " + utf8(tmp.errorString()));
    const fs::path root(QFile::encodeName(tmp.path()).toStdString());
    const std::string dir = directory(id);
    for (auto it = project.files.lower_bound(dir); it != project.files.end() && it->first.starts_with(dir); ++it) {
        const fs::path to = root / it->first.substr(dir.size());
        std::error_code ec;
        fs::create_directories(to.parent_path(), ec);
        std::ofstream out(to, std::ios::binary);
        out.write(it->second.data(), std::streamsize(it->second.size()));
        out.close();
        if (ec || !out)
            fail(name + ": could not copy " + it->first + " to run it");
        fs::permissions(to, fs::perms::owner_all, ec);
    }

    std::vector<std::string> argv = spec.command;
    if (const fs::path cli = bundledCli(); !cli.empty() && prefab::isPrefabCommand(argv))
        argv[0] = utf8Path(cli);  // the shipped CLI, never one on PATH
    else if (!absoluteProgram(argv[0]) && inDirectory(argv[0])) {
        std::string_view rel = spec.command[0];
        while (rel.starts_with("./"))
            rel.remove_prefix(2);
        if (!project::safeEntryPath(rel))
            fail(name + ": the program " + spec.command[0] + " is not a file in " + dir);
        argv[0] = (root / rel).make_preferred().string();
    }

    const std::string out = execute(runningSlot, argv, utf8(tmp.path()), stdinJson, name, spec.command[0], options);
    const int width = layer.width() > 0 ? layer.width() : project.layers.width();
    try {
        return cellsFromOutput(out, width, spec.key);
    } catch (const GeneratorError& e) {
        fail(name + ": " + e.what());
    }
}

namespace {

std::string runIn(Slot& slot, const std::vector<std::string>& command, std::string_view stdinData,
                  const std::string& name, const RunOptions& options) {
    if (command.empty() || command[0].empty())
        fail(name + ": no program to run");
    for (const std::string& arg : command)
        if (arg.find('\0') != std::string::npos)
            fail(name + ": an argument holds a NUL");
    if (!absoluteProgram(command[0]) && inDirectory(command[0]))
        fail(name + ": the program " + command[0] + " is neither a name on PATH nor an absolute path");
    refuseIgnoredSigchld(name);
    QTemporaryDir tmp;
    if (!tmp.isValid())
        fail(name + ": no temporary directory to run " + command[0] + " in: " + utf8(tmp.errorString()));
    return execute(slot, command, utf8(tmp.path()), stdinData, name, command[0], options);
}

} // namespace

std::string runCommand(const std::vector<std::string>& command, std::string_view stdinData, const std::string& name,
                       const RunOptions& options) {
    return runIn(runningSlot, command, stdinData, name, options);
}

std::string probeCommand(const std::vector<std::string>& command, const std::string& name, const RunOptions& options) {
    // one probe at a time, so the probe slot holds every probe running
    static std::mutex one;
    const std::lock_guard lock(one);
    return runIn(probingSlot, command, {}, name, options);
}

void refresh(project::Project& project, LayerId id, const RunOptions& options) {
    Canvas cells = run(project, id, options);
    project.layers.find(id)->cells = std::move(cells);
}

std::map<std::string, std::string> readDirectory(const std::filesystem::path& dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    // a junction is a link here too (links.h)
    if (!fs::is_directory(linkStatus(dir, ec)))
        fail(dir.string() + ": not a directory");
    std::map<std::string, std::string> files;
    std::size_t total = 0;
    fs::recursive_directory_iterator it(dir, ec);
    if (ec)
        fail(dir.string() + ": " + ec.message());
    for (const fs::recursive_directory_iterator end; it != end; it.increment(ec)) {
        if (ec)
            fail(dir.string() + ": " + ec.message());
        const fs::path& p = it->path();
        std::error_code entryEc;  // ec is the step's alone, checked after the loop too
        if (p.filename().string().starts_with(".")) {
            it.disable_recursion_pending();  // never walked into, whatever it is
            continue;
        }
        const fs::file_status st = linkStatus(*it, entryEc);
        if (fs::is_directory(st))
            continue;
        if (!fs::is_regular_file(st))
            fail(p.string() + ": not a plain file (a generator's files can't be links, pipes or devices)");
        if (files.size() == kMaxDirectoryFiles)
            fail(dir.string() + ": more than " + std::to_string(kMaxDirectoryFiles) + " files");
        std::string bytes;
        try {
            // through its opened handle, so a FIFO swapped in is never waited on
            bytes = readRegular(p, kMaxDirectoryBytes - total);
        } catch (const RegularFileError& e) {
            switch (e.reason) {
            case RegularFileError::Reason::NotRegular: fail(p.string() + ": " + e.what());
            case RegularFileError::Reason::TooLarge: fail(p.string() + ": input too large");
            case RegularFileError::Reason::Missing:
            case RegularFileError::Reason::Unreadable: break;
            }
            fail(p.string() + ": " + e.systemMessage());
        }
        total += bytes.size();
        files.emplace(fs::relative(p, dir).generic_string(), std::move(bytes));
    }
    // a failed step (a directory it can't open) can leave the iterator at its
    // end, which ends the loop before the check at its top
    if (ec)
        fail(dir.string() + ": " + ec.message());
    return files;
}

std::string directoryLayerName(const std::filesystem::path& dir) {
    std::filesystem::path d = std::filesystem::absolute(dir).lexically_normal();
    if (d.filename().empty())
        d = d.parent_path();
    return d.filename().string();
}

LayerId add(project::Project& project, const std::map<std::string, std::string>& files, std::string name,
            const RunOptions& options) {
    return add(project, files, std::move(name), CellRect{0, 0, project.layers.width(), project.layers.height()},
               options);
}

LayerId add(project::Project& project, const std::map<std::string, std::string>& files, std::string name,
            const CellRect& rect, const RunOptions& options) {
    if (rect.empty() || rect.x < 0 || rect.y < 0 || rect.x + rect.width > project.layers.width() ||
        rect.y + rect.height > project.layers.height())
        fail("the layer " + std::to_string(rect.width) + "x" + std::to_string(rect.height) + " at " +
             std::to_string(rect.x) + "," + std::to_string(rect.y) + " is not on the canvas");
    if (!files.contains(std::string(kSpecFile)))
        fail("a generator needs a " + std::string(kSpecFile));
    parseSpec(files.at(std::string(kSpecFile)));
    project::Project p = project;
    LayerId id = 0;
    try {
        id = p.layers.add(makeLayer(LayerKind::Generator, rect.width, rect.height, std::move(name), rect.x, rect.y));
    } catch (const LayerError& e) {
        fail(e.what());
    }
    const std::string dir = directory(id);
    for (auto it = p.files.lower_bound(dir); it != p.files.end() && it->first.starts_with(dir); ++it)
        fail("the project already has files in " + dir + " (" + it->first + ")");
    for (const auto& [path, bytes] : files) {
        if (!project::safeEntryPath(dir + path))
            fail("a generator can't hold the file " + path + " (" + dir + path + " is not a path a project takes)");
        p.files[dir + path] = bytes;
    }
    refresh(p, id, options);
    project = std::move(p);
    return id;
}

} // namespace bw::generator
