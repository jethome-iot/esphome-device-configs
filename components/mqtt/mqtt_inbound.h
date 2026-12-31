#pragma once
// JetHome: not upstream's. How the client copies an inbound event for the main loop and queues it
// (#378, #456). Free of ESP-IDF, so the host tests build it.

#include <cstddef>
#include <cstring>
#include "esphome/core/helpers.h"

namespace esphome::mqtt {

/// An inbound event's topic, nul-terminated, then its data, in one block from PSRAM, from internal
/// RAM when there is none. RAMAllocator answers nullptr when there is no room, and assign() says so;
/// the std::string and std::vector upstream copies into abort instead, the firmware being built
/// without exceptions (#456). A burst of retained messages leaves its blocks in the pool's events,
/// so internal RAM keeps none of them where PSRAM is (#378). The block is kept for the next event, as
/// upstream keeps the vector's capacity; an event with no topic and a byte or two of data, such as a
/// SUBACK, fits inline and allocates nothing.
template<class Allocator = RAMAllocator<char>> class InboundText {
 public:
  InboundText() = default;
  InboundText(const InboundText &) = delete;
  InboundText &operator=(const InboundText &) = delete;
  ~InboundText() {
    if (this->block_ != nullptr)
      Allocator().deallocate(this->block_, this->block_size_);
  }

  /// Copies the topic and the data; false when there was no room for them, the text then empty.
  bool assign(const char *topic, size_t topic_len, const char *data, size_t data_len) {
    if (topic == nullptr)
      topic_len = 0;
    if (data == nullptr)
      data_len = 0;
    const size_t need = topic_len + 1 + data_len;
    char *text = this->inline_;
    if (need > sizeof(this->inline_)) {
      if (need > this->block_size_) {
        Allocator allocator;
        char *grown = allocator.allocate(need);
        if (grown == nullptr) {
          this->clear();
          return false;
        }
        if (this->block_ != nullptr)
          allocator.deallocate(this->block_, this->block_size_);
        this->block_ = grown;
        this->block_size_ = need;
      }
      text = this->block_;
    }
    if (topic_len != 0)
      std::memcpy(text, topic, topic_len);
    text[topic_len] = '\0';
    if (data_len != 0)
      std::memcpy(text + topic_len + 1, data, data_len);
    this->text_ = text;
    this->topic_len_ = topic_len;
    this->data_len_ = data_len;
    return true;
  }

  /// Empties the text; the block stays for the next event.
  void clear() {
    this->inline_[0] = '\0';
    this->text_ = this->inline_;
    this->topic_len_ = 0;
    this->data_len_ = 0;
  }

  const char *topic() const { return this->text_; }
  size_t topic_len() const { return this->topic_len_; }
  const char *data() const { return this->text_ + this->topic_len_ + 1; }
  size_t data_len() const { return this->data_len_; }

 protected:
  char inline_[16]{};
  char *text_{inline_};
  char *block_{nullptr};
  size_t block_size_{0};
  size_t topic_len_{0};
  size_t data_len_{0};
};

/// Queues an event the MQTT task fills for the main loop. `fill(event)` copies the source into the
/// event and returns false when the copy found no room, having left the event one the loop passes
/// over: it still goes through the queue, which keeps the pool's free list single-producer, and
/// counts as dropped. An empty pool drops the event and counts it, as upstream does. Returns whether
/// the event was queued.
template<class Event, class Pool, class Queue, class Fill> bool queue_inbound(Pool &pool, Queue &queue, Fill &&fill) {
  Event *event = pool.allocate();
  if (event == nullptr) {
    queue.increment_dropped_count();
    return false;
  }
  if (!fill(*event))
    queue.increment_dropped_count();
  // The pool holds one event fewer than the queue, so the push always succeeds
  queue.push(event);
  return true;
}

}  // namespace esphome::mqtt
