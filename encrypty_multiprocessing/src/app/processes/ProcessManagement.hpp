#ifndef PROCESS_MANAGEMENT_HPP
#define PROCESS_MANAGEMENT_HPP

#include "Task.hpp"
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <semaphore.h>
#include <thread>
#include <vector>

// Multithreading backend.
//
// A fixed pool of worker threads drains a bounded task queue. Producers block
// on the empty-slot semaphore when the queue is full and workers block on the
// item semaphore when it is empty, so backpressure is handled by the
// semaphores rather than by spinning. The mutex guards only the ring buffer
// indices - the encryption itself runs outside it, which is what lets the
// workers actually run in parallel.
class ProcessManagement
{
public:
    ProcessManagement();
    ~ProcessManagement();

    // Copies the task into the queue. Blocks while the queue is full.
    bool submitToQueue(std::unique_ptr<Task> task);

    // Blocks until every submitted task has been executed.
    void waitForAll();

    unsigned workerCount() const { return static_cast<unsigned>(workers.size()); }
    int failedTasks() const { return failed.load(); }

private:
    static constexpr int QUEUE_CAPACITY = 1000;
    static constexpr int TASK_SLOT_SIZE = 256;

    void workerLoop();
    void shutdown();

    struct SharedMemory {
        std::atomic<int> size;
        char tasks[QUEUE_CAPACITY][TASK_SLOT_SIZE];
        std::atomic<int> front;
        std::atomic<int> rear;
    };

    SharedMemory* sharedMem = nullptr;
    int shmFd = -1;

    sem_t* itemsSemaphore = nullptr;
    sem_t* emptySlotsSemaphore = nullptr;

    static constexpr const char* SHM_NAME = "/my_queue";
    static constexpr const char* ITEMS_SEM_NAME = "/items_semaphore";
    static constexpr const char* EMPTY_SEM_NAME = "/empty_slots_semaphore";

    std::mutex queueLock;
    std::condition_variable drained;
    int inFlight = 0;

    std::vector<std::thread> workers;
    std::atomic<bool> shuttingDown{false};
    std::atomic<int> failed{0};
};

#endif
