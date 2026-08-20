#ifndef PROCESS_MANAGEMENT_HPP
#define PROCESS_MANAGEMENT_HPP

#include "Task.hpp"
#include <memory>
#include <string>
#include <sys/types.h>

// Multiprocessing backend.
//
// Every task is handed to a freshly forked child that immediately replaces
// itself with the standalone `cryption` worker via execv, so a crash or a
// corrupt file can only ever take down the process handling that one file.
// The parent keeps at most maxWorkers children alive at a time and reaps them
// with waitpid, which is what bounds the concurrency.
class ProcessManagement
{
public:
    explicit ProcessManagement(std::string workerPath = "./cryption");
    ~ProcessManagement();

    // Forks a worker for this task. Blocks while the worker pool is full.
    bool submitToQueue(std::unique_ptr<Task> task);

    // Reaps every outstanding child. Called by the destructor too.
    void waitForAll();

    unsigned workerCount() const { return maxWorkers; }
    int failedTasks() const { return failed; }

private:
    // Reaps a single child. Returns false when there was nothing to reap.
    bool reapOne(bool blocking);

    std::string workerPath;
    unsigned maxWorkers;
    unsigned activeWorkers = 0;
    int failed = 0;
};

#endif
