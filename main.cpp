#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <string>

#include "./src/app/fileHandling/IO.hpp"
#include "./src/app/processes/ProcessManagement.hpp"
#include "./src/app/processes/Task.hpp"

namespace fs = std::filesystem;

int main(int argc, char* argv[]) {
    std::string directory;
    std::string action;

    // Positional args keep the benchmark scriptable; fall back to prompting.
    if (argc >= 3) {
        directory = argv[1];
        action = argv[2];
    } else {
        std::cout << "Enter the directory path: ";
        std::getline(std::cin, directory);
        std::cout << "Enter the action (encrypt/decrypt): ";
        std::getline(std::cin, action);
    }

    std::transform(action.begin(), action.end(), action.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    if (action != "encrypt" && action != "decrypt") {
        std::cerr << "Usage: " << argv[0] << " <directory> <encrypt|decrypt>\n";
        return 1;
    }

    if (!fs::exists(directory) || !fs::is_directory(directory)) {
        std::cerr << "Invalid directory path: " << directory << "\n";
        return 1;
    }

    const Action taskAction =
        (action == "encrypt") ? Action::ENCRYPT : Action::DECRYPT;

    try {
        ProcessManagement processManagement;
        std::size_t submitted = 0;
        std::size_t skipped = 0;

        const auto start = std::chrono::steady_clock::now();

        for (const auto& entry : fs::recursive_directory_iterator(directory)) {
            if (!entry.is_regular_file()) {
                continue;
            }

            const std::string filePath = entry.path().string();
            IO io(filePath);
            std::fstream f_stream = io.getFileStream();
            if (!f_stream.is_open()) {
                ++skipped;
                continue;
            }

            auto task = std::make_unique<Task>(std::move(f_stream), taskAction,
                                               filePath);
            if (processManagement.submitToQueue(std::move(task))) {
                ++submitted;
            } else {
                ++skipped;
            }
        }

        processManagement.waitForAll();

        const double elapsed =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
                .count();

        std::cout << "backend=multiprocess"
                  << " workers=" << processManagement.workerCount()
                  << " files=" << submitted
                  << " skipped=" << skipped
                  << " failed=" << processManagement.failedTasks()
                  << " elapsed=" << std::fixed << std::setprecision(3) << elapsed
                  << "s throughput="
                  << (elapsed > 0 ? static_cast<double>(submitted) / elapsed : 0)
                  << "files/s" << std::endl;
    } catch (const fs::filesystem_error& ex) {
        std::cerr << "Filesystem error: " << ex.what() << "\n";
        return 1;
    } catch (const std::exception& ex) {
        std::cerr << "Error: " << ex.what() << "\n";
        return 1;
    }

    return 0;
}
