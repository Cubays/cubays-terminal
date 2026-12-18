#pragma once
// One terminal session: a pseudo console (ConPTY) running the start command, its whole process tree in a job
// object that kills it when the job handle closes (session stop, mod unload, Cubase exit or crash).
// Output is read on a worker thread and handed out through `onOutput`; input is written on a second worker
// thread, so a slow program never blocks Cubase's UI thread.
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace term {

class Session {
public:
    struct Callbacks {
        // Worker threads: new output is waiting (take it with takeOutput on the UI thread). Called once per batch.
        std::function<void()> onOutput;
        // Thread pool: the program exited (code in exitCode()).
        std::function<void()> onExit;
    };

    Session() = default;
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Starts `cmdLine` in `workDir` with `env` ("NAME=value" entries) on a cols x rows console. False on failure,
    // `err` says which call failed.
    bool start(const std::wstring& cmdLine, const std::wstring& workDir, const std::vector<std::wstring>& env,
               int cols, int rows, Callbacks cb, std::string& err);
    // Ends the program and its whole process tree, then the console. Safe to call twice.
    void stop();
    // After a fault on the UI thread (a lock of this session may be left held there): ends the process tree at once and
    // closes the console on threads of its own, without taking a lock or waiting for anything. The object must never be
    // freed afterwards (its worker threads may still use it).
    void abandon();

    void write(std::string bytes);                 // queued for the writer thread
    void resize(int cols, int rows);
    std::string takeOutput();                      // everything read since the last call

    bool running() const { return running_.load(); }
    DWORD pid() const { return pid_; }
    DWORD exitCode() const { return exitCode_.load(); }
    // Processes alive in the session's job (the program and everything it started): 0 once the session is stopped.
    int processCount() const;

private:
    void readerLoop();
    void writerLoop();
    static void CALLBACK exitCallback(void* self, BOOLEAN);

    HPCON pc_ = nullptr;
    HANDLE in_ = nullptr;        // our end of the console's input pipe
    HANDLE out_ = nullptr;       // our end of the console's output pipe
    HANDLE job_ = nullptr;
    HANDLE proc_ = nullptr;
    HANDLE wait_ = nullptr;
    DWORD pid_ = 0;
    int cols_ = 0, rows_ = 0;
    Callbacks cb_;

    std::atomic<bool> running_{ false };
    std::atomic<bool> stopping_{ false };
    std::atomic<DWORD> exitCode_{ 0 };

    std::thread reader_, writer_;
    std::mutex outMu_;
    std::string outBuf_;
    bool outSignalled_ = false;

    std::mutex inMu_;
    std::condition_variable inCv_;
    std::deque<std::string> inQueue_;
};

} // namespace term
