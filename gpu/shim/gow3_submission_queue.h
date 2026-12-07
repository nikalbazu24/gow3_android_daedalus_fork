// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <mutex>

namespace AmdGpu {

/// The consumer retires work with the queue mutex acquired before the
/// submission mutex. Keep that order and publish the accounting before
/// releasing the queue, so a consumer cannot see uncounted work.
template <typename Enqueue, typename Account>
void PublishSubmission(std::mutex& queue_mutex, std::mutex& submit_mutex, Enqueue&& enqueue,
                       Account&& account) {
    std::scoped_lock queue_lock{queue_mutex};
    enqueue();
    std::scoped_lock submit_lock{submit_mutex};
    account();
}

} // namespace AmdGpu
