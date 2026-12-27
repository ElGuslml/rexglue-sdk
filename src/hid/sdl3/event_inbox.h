/**
 * @file        hid/sdl3/event_inbox.h
 * @brief       The events SDL's watch posts from any thread, until a reader applies them to the controllers.
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace rex::hid {

template <typename Event>
class EventInbox {
 public:
  EventInbox() { pending_.reserve(64); }

  /** `device`: a controller came or went. The revision tells it only once the event can be taken: a reader that has seen
   *  the new revision and then takes the events finds this one among them. */
  void Post(const Event& event, bool device, std::atomic<uint64_t>& revision) {
    std::lock_guard<std::mutex> guard(mutex_);
    pending_.push_back(event);
    if (device) {
      ++revision;
    }
  }

  /** The events in the order they came. Take `state`, the lock they are applied under, first and hold it until they are:
   *  otherwise a second reader can apply later ones before them, and a button stays down. */
  std::vector<Event> Take([[maybe_unused]] const std::unique_lock<std::mutex>& state) {
    std::vector<Event> events;
    std::lock_guard<std::mutex> guard(mutex_);
    events.swap(pending_);
    return events;
  }

 private:
  std::mutex mutex_;
  std::vector<Event> pending_;
};

}  // namespace rex::hid
