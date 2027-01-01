/* Work on other threads. A web page has one thread only: there the work is
   done right away, and a future is ready as soon as it is handed out. */

#pragma once

#include <future>
#include <thread>
#include <type_traits>

namespace job {

#ifdef __EMSCRIPTEN__
struct Thread {
    template <class F, class... A> explicit Thread(F&& f, A&&... a) { f(a...); }
    bool joinable() const { return false; }
    void join() {}
    void detach() {}
};
inline unsigned cores() { return 1; }
template <class F, class... A> auto async(std::launch, F&& f, A&&... a) {
    using R = std::invoke_result_t<std::decay_t<F>&, std::decay_t<A>&...>;
    std::promise<R> p;
    if constexpr (std::is_void_v<R>) { f(a...); p.set_value(); }
    else p.set_value(f(a...));
    return p.get_future();
}
#else
using Thread = std::thread;
using std::async;
inline unsigned cores() { return std::thread::hardware_concurrency(); }
#endif

} // namespace job
