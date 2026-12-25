#pragma once
#include <QFuture>
#include <optional>

namespace iiSocietyContainer::detail {

// Completion and indexed notifications can also arrive for a cancelled,
// empty or exceptional future. Observe only a published value. The owner
// chooses an operation-specific failure and retires its own busy state.
template<class T>
[[nodiscard]] std::optional<T> publishedResult(const QFuture<T> &future, int index = 0) noexcept {
    try {
        if (index < 0 || future.isCanceled() || !future.isResultReadyAt(index)) return {};
        return future.resultAt(index);
    } catch (...) { return {}; }
}
}
