#include "test_framework.hpp"

#include <cstring>
#include <vector>

namespace mote::test {

namespace {

struct State {
    std::vector<TestCase> tests;
    std::vector<Failure> failures;
    int failureCounter = 0;
};

__unsafe State globalState;

}

bool registerTest(const char* name, std::function<void()> run) {
    globalState.tests.push_back(TestCase{std::string(name), std::move(run)});
    return true;
}

size_t testCount() {
    return globalState.tests.size();
}

std::string testName(size_t index) {
    if (index >= globalState.tests.size()) {
        return {};
    }
    return globalState.tests[index].name;
}

void runTest(size_t index) {
    if (index < globalState.tests.size()) {
        globalState.tests[index].run();
    }
}

void addFailure(const Failure& failure) {
    globalState.failures.push_back(failure);
}

void clearFailures() {
    globalState.failures.clear();
    globalState.failureCounter = 0;
}

int failureCount() {
    return globalState.failureCounter;
}

std::vector<Failure> failureSnapshot() {
    return globalState.failures;
}

void reportFailure(const char* file, int line, const std::string& message) {
    globalState.failures.push_back(
        Failure{file != nullptr ? std::string(file) : std::string(), line, message}
    );
    ++globalState.failureCounter;
}

}

int main(int argc, char** argv) {
    const std::string filter = argc > 1 ? std::string(argv[1]) : std::string();
    int failedCases = 0;
    int ranCases = 0;
    const auto total = mote::test::testCount();
    for (size_t index = 0; index < total; ++index) {
        const auto name = mote::test::testName(index);
        if (!filter.empty() && name.find(filter) == std::string::npos) {
            continue;
        }

        ++ranCases;
        mote::test::clearFailures();
        mote::test::runTest(index);
        if (mote::test::failureCount() > 0) {
            ++failedCases;
            std::printf("FAIL %s\n", name.c_str());
            for (const auto& failure : mote::test::failureSnapshot()) {
                std::printf(
                    "  %s:%d: %s\n",
                    failure.file.c_str(),
                    failure.line,
                    failure.message.c_str()
                );
            }
        } else {
            std::printf("ok   %s\n", name.c_str());
        }
    }

    std::printf("%d cases, %d failed\n", ranCases, failedCases);
    return failedCases == 0 && ranCases > 0 ? 0 : 1;
}
