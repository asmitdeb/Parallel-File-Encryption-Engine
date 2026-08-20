#include "ProcessManagement.hpp"

#include "../encryptDecrypt/Cryption.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <sys/fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace {

unsigned detectWorkerCount() {
    if (const char* env = std::getenv("ENCRYPTY_WORKERS")) {
        const int n = std::atoi(env);
        if (n > 0) {
            return static_cast<unsigned>(n);
        }
    }
    const unsigned hw = std::thread::hardware_concurrency();
    return hw > 0 ? hw : 1u;
}

}  // namespace

ProcessManagement::ProcessManagement() {
    // Named semaphores and shm objects outlive the process that made them, so a
    // previous crashed run would otherwise hand us a stale item count here -
    // sem_open with O_CREAT ignores the initial value if the name exists.
    sem_unlink(ITEMS_SEM_NAME);
    sem_unlink(EMPTY_SEM_NAME);
    shm_unlink(SHM_NAME);

    itemsSemaphore = sem_open(ITEMS_SEM_NAME, O_CREAT, 0666, 0);
    emptySlotsSemaphore = sem_open(EMPTY_SEM_NAME, O_CREAT, 0666, QUEUE_CAPACITY);
    if (itemsSemaphore == SEM_FAILED || emptySlotsSemaphore == SEM_FAILED) {
        throw std::runtime_error("sem_open failed");
    }

    shmFd = shm_open(SHM_NAME, O_CREAT | O_RDWR, 0666);
    if (shmFd == -1) {
        throw std::runtime_error("shm_open failed");
    }
    if (ftruncate(shmFd, sizeof(SharedMemory)) == -1) {
        throw std::runtime_error("ftruncate failed");
    }

    void* mapped = mmap(nullptr, sizeof(SharedMemory), PROT_READ | PROT_WRITE,
                        MAP_SHARED, shmFd, 0);
    if (mapped == MAP_FAILED) {
        throw std::runtime_error("mmap failed");
    }

    sharedMem = static_cast<SharedMemory*>(mapped);
    sharedMem->front.store(0);
    sharedMem->rear.store(0);
    sharedMem->size.store(0);

    const unsigned poolSize = detectWorkerCount();
    workers.reserve(poolSize);
    for (unsigned i = 0; i < poolSize; ++i) {
        workers.emplace_back(&ProcessManagement::workerLoop, this);
    }
}

ProcessManagement::~ProcessManagement() {
    waitForAll();
    shutdown();

    if (sharedMem != nullptr) {
        munmap(sharedMem, sizeof(SharedMemory));
    }
    if (shmFd != -1) {
        close(shmFd);
    }
    shm_unlink(SHM_NAME);

    if (itemsSemaphore != nullptr) {
        sem_close(itemsSemaphore);
    }
    if (emptySlotsSemaphore != nullptr) {
        sem_close(emptySlotsSemaphore);
    }
    sem_unlink(ITEMS_SEM_NAME);
    sem_unlink(EMPTY_SEM_NAME);
}

bool ProcessManagement::submitToQueue(std::unique_ptr<Task> task) {
    const std::string taskStr = task->toString();
    if (taskStr.size() >= TASK_SLOT_SIZE) {
        std::cerr << "task record too long for queue slot: " << task->filePath
                  << "\n";
        return false;
    }
    // The queue holds the serialized record, not the handle; the worker reopens
    // the file itself.
    task.reset();

    // Blocks here when the queue is full - this is the backpressure.
    sem_wait(emptySlotsSemaphore);

    {
        std::lock_guard<std::mutex> lock(queueLock);
        const int slot = sharedMem->rear.load();
        std::snprintf(sharedMem->tasks[slot], TASK_SLOT_SIZE, "%s",
                      taskStr.c_str());
        sharedMem->rear.store((slot + 1) % QUEUE_CAPACITY);
        sharedMem->size.fetch_add(1);
    }

    sem_post(itemsSemaphore);
    return true;
}

void ProcessManagement::workerLoop() {
    for (;;) {
        sem_wait(itemsSemaphore);
        if (shuttingDown.load()) {
            return;
        }

        char taskStr[TASK_SLOT_SIZE];
        {
            std::lock_guard<std::mutex> lock(queueLock);
            const int slot = sharedMem->front.load();
            std::snprintf(taskStr, TASK_SLOT_SIZE, "%s", sharedMem->tasks[slot]);
            sharedMem->front.store((slot + 1) % QUEUE_CAPACITY);
            sharedMem->size.fetch_sub(1);
            ++inFlight;
        }
        sem_post(emptySlotsSemaphore);

        // Deliberately outside the lock: this is the actual work, and holding
        // the mutex across it would serialize the whole pool.
        try {
            executeCryption(taskStr);
        } catch (const std::exception& ex) {
            // One unreadable file must not take down the pool.
            failed.fetch_add(1);
            std::cerr << "task failed: " << ex.what() << "\n";
        }

        {
            std::lock_guard<std::mutex> lock(queueLock);
            --inFlight;
        }
        drained.notify_all();
    }
}

void ProcessManagement::waitForAll() {
    std::unique_lock<std::mutex> lock(queueLock);
    drained.wait(lock, [this] {
        return sharedMem->size.load() == 0 && inFlight == 0;
    });
}

void ProcessManagement::shutdown() {
    if (workers.empty()) {
        return;
    }

    // Wake every worker once with the flag set so each one returns.
    shuttingDown.store(true);
    for (std::size_t i = 0; i < workers.size(); ++i) {
        sem_post(itemsSemaphore);
    }
    for (std::thread& worker : workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }
    workers.clear();
}
