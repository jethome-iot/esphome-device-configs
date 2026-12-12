#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include "esphome/components/web_server_base/web_server_base.h"

#ifdef USE_ESP32
#include <esp_http_server.h>
#endif

namespace esphome::chunk_writer {

/// ArduinoJson's writer that sends the text a buffer at a time, so no answer is ever one block
/// of its own size: `serializeJson(doc, writer)`, then finish(). On the host the stand-in's
/// stream takes the chunks.
class ChunkWriter {
 public:
  /// `status` is the status line for anything but 200, e.g. "400 Bad Request": httpd keeps the
  /// pointer rather than a copy, so it must be a literal.
  ChunkWriter(AsyncWebServerRequest *request, char *buffer, size_t size, const char *status = nullptr)
      : request_(request), buffer_(buffer), size_(size) {
#ifdef USE_ESP32
    if (status != nullptr)
      httpd_resp_set_status(*request, status);
    httpd_resp_set_type(*request, "application/json");
    // web_server_base's one default header: a whole answer gets it through web_server_idf's
    // send(), which a chunked one never goes through.
    httpd_resp_set_hdr(*request, "Access-Control-Allow-Origin", "*");
#else
    this->stream_ = request->beginResponseStream("application/json");
    if (status != nullptr)
      this->stream_->code = atoi(status);
#endif
  }
  size_t write(uint8_t c) { return this->write(&c, 1); }
  size_t write(const uint8_t *data, size_t length) {
    for (size_t done = 0; done < length;) {
      const size_t n = std::min(length - done, this->size_ - this->used_);
      memcpy(this->buffer_ + this->used_, data + done, n);
      this->used_ += n;
      done += n;
      if (this->used_ == this->size_)
        this->flush_();
    }
    return length;
  }
  size_t write(const char *text) { return this->write(reinterpret_cast<const uint8_t *>(text), strlen(text)); }
  void finish() {
    this->flush_();
#ifdef USE_ESP32
    // Ends the body even after a chunk failed: the client sees it cut short, not hanging.
    httpd_resp_send_chunk(*this->request_, nullptr, 0);
#else
    this->request_->send(this->stream_);
#endif
  }

 protected:
  void flush_() {
#ifdef USE_ESP32
    if (this->used_ > 0 && !this->failed_)
      this->failed_ = httpd_resp_send_chunk(*this->request_, this->buffer_, this->used_) != ESP_OK;
#else
    if (this->used_ > 0)
      this->stream_->print(std::string(this->buffer_, this->used_));
#endif
    this->used_ = 0;
  }
  AsyncWebServerRequest *request_;
  char *buffer_;
  size_t size_;
  size_t used_{0};
#ifdef USE_ESP32
  bool failed_{false};
#else
  AsyncResponseStream *stream_;
#endif
};

}  // namespace esphome::chunk_writer
