#include "session.h"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace term {

namespace {
constexpr size_t kMaxPending = 8u << 20;      // output kept while nobody takes it (page not loaded yet): last 8 MB

std::string lastError(const char* what)
{
    char b[96];
    snprintf(b, sizeof b, "%s failed (%lu)", what, GetLastError());
    return b;
}
} // namespace

Session::~Session() { stop(); }

bool Session::start(const std::wstring& cmdLine, const std::wstring& workDir, const std::vector<std::wstring>& env,
                    int cols, int rows, Callbacks cb, std::string& err)
{
    stop();
    cb_ = std::move(cb);
    cols_ = std::clamp(cols, 2, 1000);
    rows_ = std::clamp(rows, 2, 1000);
    {
        std::lock_guard<std::mutex> lk(outMu_);
        outBuf_.clear();
        outSignalled_ = false;
    }
    {
        std::lock_guard<std::mutex> lk(inMu_);     // stopping_ changes under inMu_: the writer's wait sees it
        stopping_ = false;
        inQueue_.clear();
    }

    HANDLE inRead = nullptr, outWrite = nullptr;
    if (!CreatePipe(&inRead, &in_, nullptr, 0)) { err = lastError("CreatePipe"); return false; }
    if (!CreatePipe(&out_, &outWrite, nullptr, 0)) {
        err = lastError("CreatePipe");
        CloseHandle(inRead); CloseHandle(in_); in_ = nullptr;
        return false;
    }
    HRESULT hr = CreatePseudoConsole({ (SHORT)cols_, (SHORT)rows_ }, inRead, outWrite, 0, &pc_);
    CloseHandle(inRead);       // the console holds its own copies
    CloseHandle(outWrite);
    if (FAILED(hr)) {
        char b[64];
        snprintf(b, sizeof b, "CreatePseudoConsole failed (0x%08lx)", (unsigned long)hr);
        err = b;
        pc_ = nullptr;
        stop();
        return false;
    }

    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<unsigned char> attrBuf(attrSize);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize) ||
        !UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, pc_, sizeof(HPCON), nullptr, nullptr)) {
        err = lastError("UpdateProcThreadAttribute");
        stop();
        return false;
    }

    job_ = CreateJobObjectW(nullptr, nullptr);
    if (!job_) {
        err = lastError("CreateJobObject");
        DeleteProcThreadAttributeList(attrs);
        stop();
        return false;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jl{};
    jl.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &jl, sizeof jl);

    std::vector<wchar_t> block;
    for (auto& e : env) {
        block.insert(block.end(), e.begin(), e.end());
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    std::vector<wchar_t> cmd(cmdLine.begin(), cmdLine.end());
    cmd.push_back(L'\0');

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.lpAttributeList = attrs;
    PROCESS_INFORMATION pi{};
    // Suspended until it is in the job, so not even a child it starts at once can escape the job.
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                             EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
                             block.data(), workDir.empty() ? nullptr : workDir.c_str(), &si.StartupInfo, &pi);
    if (!ok) err = lastError("CreateProcess");
    DeleteProcThreadAttributeList(attrs);
    if (!ok) { stop(); return false; }
    if (!AssignProcessToJobObject(job_, pi.hProcess)) {
        err = lastError("AssignProcessToJobObject");
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        stop();
        return false;
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    proc_ = pi.hProcess;
    pid_ = pi.dwProcessId;
    running_ = true;

    reader_ = std::thread([this] { readerLoop(); });
    writer_ = std::thread([this] { writerLoop(); });
    if (!RegisterWaitForSingleObject(&wait_, proc_, &Session::exitCallback, this, INFINITE, WT_EXECUTEONLYONCE))
        wait_ = nullptr;
    return true;
}

void CALLBACK Session::exitCallback(void* p, BOOLEAN)
{
    auto* s = static_cast<Session*>(p);
    DWORD code = 0;
    if (s->proc_ && GetExitCodeProcess(s->proc_, &code)) s->exitCode_ = code;
    s->running_ = false;
    if (!s->stopping_ && s->cb_.onExit) s->cb_.onExit();
}

void Session::readerLoop()
{
    char buf[16384];
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(out_, buf, sizeof buf, &got, nullptr) || got == 0) break;
        bool signal = false;
        {
            std::lock_guard<std::mutex> lk(outMu_);
            outBuf_.append(buf, got);
            if (outBuf_.size() > kMaxPending) outBuf_.erase(0, outBuf_.size() - kMaxPending);
            if (!outSignalled_) { outSignalled_ = true; signal = true; }
        }
        if (signal && !stopping_ && cb_.onOutput) cb_.onOutput();
    }
}

void Session::writerLoop()
{
    for (;;) {
        std::string chunk;
        {
            std::unique_lock<std::mutex> lk(inMu_);
            inCv_.wait(lk, [this] { return stopping_ || !inQueue_.empty(); });
            if (stopping_) return;
            chunk = std::move(inQueue_.front());
            inQueue_.pop_front();
        }
        size_t off = 0;
        while (off < chunk.size()) {
            DWORD wrote = 0;
            if (!WriteFile(in_, chunk.data() + off, (DWORD)std::min<size_t>(chunk.size() - off, 65536), &wrote, nullptr))
                return;
            off += wrote;
        }
    }
}

std::string Session::takeOutput()
{
    std::lock_guard<std::mutex> lk(outMu_);
    std::string s;
    s.swap(outBuf_);
    outSignalled_ = false;
    return s;
}

void Session::write(std::string bytes)
{
    if (bytes.empty() || !in_) return;
    {
        std::lock_guard<std::mutex> lk(inMu_);
        inQueue_.push_back(std::move(bytes));
    }
    inCv_.notify_one();
}

int Session::processCount() const
{
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
    if (!job_ || !QueryInformationJobObject(job_, JobObjectBasicAccountingInformation, &info, sizeof info, nullptr)) return 0;
    return (int)info.ActiveProcesses;
}

void Session::resize(int cols, int rows)
{
    cols = std::clamp(cols, 2, 1000);
    rows = std::clamp(rows, 2, 1000);
    if (!pc_ || (cols == cols_ && rows == rows_)) return;
    cols_ = cols;
    rows_ = rows;
    ResizePseudoConsole(pc_, { (SHORT)cols, (SHORT)rows });
}

void Session::stop()
{
    {
        // Under inMu_: set between the writer's predicate check and its wait, the wake-up below would be lost
        // and the join would never return.
        std::lock_guard<std::mutex> lk(inMu_);
        stopping_ = true;
    }
    if (wait_) {
        UnregisterWaitEx(wait_, INVALID_HANDLE_VALUE);   // waits for a callback already running
        wait_ = nullptr;
    }
    if (job_) {
        TerminateJobObject(job_, 1);                     // the program and everything it started
        CloseHandle(job_);
        job_ = nullptr;
    }
    if (pc_) {
        ClosePseudoConsole(pc_);                         // the console host ends; both pipes break
        pc_ = nullptr;
    }
    if (writer_.joinable()) {
        inCv_.notify_all();
        CancelSynchronousIo(writer_.native_handle());
        writer_.join();
    }
    if (out_ && reader_.joinable()) CancelSynchronousIo(reader_.native_handle());
    if (reader_.joinable()) reader_.join();
    if (in_) { CloseHandle(in_); in_ = nullptr; }
    if (out_) { CloseHandle(out_); out_ = nullptr; }
    if (proc_) { CloseHandle(proc_); proc_ = nullptr; }
    running_ = false;
    pid_ = 0;
}

namespace {
// Before Windows 11 24H2, ClosePseudoConsole waits until the console's output is read, and the reader thread may be
// stuck on outMu_ for good: one thread closes the console, another reads the pipe empty until the console host is gone.
DWORD WINAPI closeConsole(void* pc)
{
    ClosePseudoConsole(static_cast<HPCON>(pc));
    return 0;
}

DWORD WINAPI drainOutput(void* out)
{
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(static_cast<HANDLE>(out), buf, sizeof buf, &got, nullptr) && got) {}
    return 0;
}

void runDetached(LPTHREAD_START_ROUTINE fn, void* arg)
{
    if (HANDLE t = CreateThread(nullptr, 0, fn, arg, 0, nullptr)) CloseHandle(t);
}
} // namespace

// No lock and no wait (the faulted frame may hold inMu_ or outMu_): stopping_ is set without inMu_, so a writer between
// its check and its wait may stay blocked, as may a worker stuck on a held lock; both cost a thread, never the UI. The
// pipe and process handles stay open for them (the object is leaked). abandon itself allocates nothing from the heap
// (the heap may be what faulted); the two threads it starts are Windows' own allocation (CreateThread).
void Session::abandon()
{
    stopping_ = true;                                    // silences onOutput / onExit
    running_ = false;
    if (wait_) {
        UnregisterWait(wait_);                           // does not wait for a callback already running
        wait_ = nullptr;
    }
    if (job_) {
        TerminateJobObject(job_, 1);                     // the program and everything it started, now
        CloseHandle(job_);
        job_ = nullptr;
    }
    inCv_.notify_all();
    if (writer_.joinable()) CancelSynchronousIo(writer_.native_handle());
    if (reader_.joinable()) CancelSynchronousIo(reader_.native_handle());
    if (pc_) {
        runDetached(closeConsole, pc_);
        pc_ = nullptr;
    }
    if (out_) runDetached(drainOutput, out_);
}

} // namespace term
