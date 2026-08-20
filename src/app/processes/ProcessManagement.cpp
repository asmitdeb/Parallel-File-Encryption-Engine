#include "ProcessManagement.hpp"

#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>

namespace {

unsigned detectWorkerCount() {
    if (const char* env = std::getenv("ENCRYPTY_WORKERS")) {
        const int n = std::atoi(env);
        if (n > 0) {
            return static_cast<unsigned>(n);
        }
    }
    const long cores = sysconf(_SC_NPROCESSORS_ONLN);
    return cores > 0 ? static_cast<unsigned>(cores) : 1u;
}

}  // namespace

ProcessManagement::ProcessManagement(std::string workerPath)
    : workerPath(std::move(workerPath)), maxWorkers(detectWorkerCount()) {
    if (access(this->workerPath.c_str(), X_OK) != 0) {
        throw std::runtime_error("worker binary not executable: " +
                                 this->workerPath + " (run `make` first)");
    }
}

ProcessManagement::~ProcessManagement() {
    waitForAll();
}

bool ProcessManagement::submitToQueue(std::unique_ptr<Task> task) {
    // Bound the fan-out: wait for a running worker to finish before starting
    // another one. Without this the submit loop would fork once per file with
    // no ceiling.
    while (activeWorkers >= maxWorkers) {
        if (!reapOne(true)) {
            break;
        }
    }

    const std::string taskStr = task->toString();
    // The worker reopens the file by path, so the parent's handle must not be
    // inherited across the fork.
    task.reset();

    const pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return false;
    }

    if (pid == 0) {
        char* argv[3];
        argv[0] = const_cast<char*>(workerPath.c_str());
        argv[1] = const_cast<char*>(taskStr.c_str());
        argv[2] = nullptr;
        execv(workerPath.c_str(), argv);

        // Only reachable if execv failed. _exit is what keeps a failed child
        // from returning into the parent's submit loop and forking again.
        perror("execv");
        _exit(127);
    }

    ++activeWorkers;
    return true;
}

bool ProcessManagement::reapOne(bool blocking) {
    int status = 0;
    const pid_t pid = waitpid(-1, &status, blocking ? 0 : WNOHANG);
    if (pid <= 0) {
        return false;
    }

    --activeWorkers;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        ++failed;
    }
    return true;
}

void ProcessManagement::waitForAll() {
    while (activeWorkers > 0) {
        if (!reapOne(true)) {
            break;
        }
    }
}
