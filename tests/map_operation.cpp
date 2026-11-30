#include "CalendarMapOperation.h"
#include <atomic>
#include <stdexcept>
#include <thread>

static void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

int main() {
    int value = 1;
    {
        int cancelled = 0, released = 0;
        CalendarMapOperation operation;
        operation.cancel = [&](void* p) { check(p == &value, "Wrong cancelled handle"); ++cancelled; };
        operation.release = [&](void* p) { check(p == &value, "Wrong released handle"); ++released; };
        installMapHandle(operation, &value); finishMapOperation(operation); cancelMapOperation(operation);
        check(released == 1 && cancelled == 0, "A finished handle was not released exactly once");
    }
    {
        int cancelled = 0, released = 0;
        CalendarMapOperation operation;
        operation.cancel = [&](void*) { ++cancelled; }; operation.release = [&](void*) { ++released; };
        installMapHandle(operation, &value); cancelMapOperation(operation); cancelMapOperation(operation); finishMapOperation(operation);
        check(cancelled == 1 && released == 0, "A cancelled handle was not consumed exactly once");
    }
    {
        int cancelled = 0, released = 0;
        CalendarMapOperation operation;
        operation.cancel = [&](void*) { ++cancelled; }; operation.release = [&](void*) { ++released; };
        cancelMapOperation(operation); installMapHandle(operation, &value); finishMapOperation(operation);
        check(cancelled == 1 && released == 0, "Cancellation before handle installation was lost");
    }
    {
        int cancelled = 0, released = 0;
        CalendarMapOperation operation;
        operation.cancel = [&](void*) { ++cancelled; }; operation.release = [&](void*) { ++released; };
        finishMapOperation(operation); installMapHandle(operation, &value);
        check(cancelled == 0 && released == 1, "Completion before handle installation leaked it");
    }
    for (int attempt = 0; attempt < 200; ++attempt) {
        std::atomic<int> consumed{0};
        CalendarMapOperation operation;
        operation.cancel = [&](void*) { ++consumed; }; operation.release = [&](void*) { ++consumed; };
        installMapHandle(operation, &value);
        std::thread cancel([&] { cancelMapOperation(operation); });
        std::thread finish([&] { finishMapOperation(operation); });
        cancel.join(); finish.join();
        check(consumed == 1, "A concurrent cancel and completion consumed the handle more than once");
    }
}
