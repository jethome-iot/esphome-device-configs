#include <gtest/gtest.h>
#include <ArduinoJson.h>
#include <string>
#include "esphome/components/chunk_writer/chunk_writer.h"

namespace esphome::chunk_writer::testing {

// Whatever the length, the body leaves in pieces no larger than the buffer and arrives whole.
TEST(ChunkWriter, SendsTheBodyABufferAtATime) {
  AsyncWebServerRequest request(HTTP_GET, "/api");
  char buffer[16];
  ChunkWriter writer(&request, buffer, sizeof(buffer));
  const std::string text(40, 'x');
  writer.write(reinterpret_cast<const uint8_t *>(text.data()), text.size());
  writer.finish();
  EXPECT_EQ(request.response_code, 200);
  EXPECT_EQ(request.response_type, "application/json");
  EXPECT_EQ(request.response_body, text);
  EXPECT_EQ(request.response_prints, 3u);  // 16, 16, 8
  EXPECT_EQ(request.response_largest_print, sizeof(buffer));
}

// ArduinoJson writes through it as it would into a string, a byte or a run at a time.
TEST(ChunkWriter, TakesWhatSerializeJsonWrites) {
  JsonDocument doc;
  for (int i = 0; i < 50; i++)
    doc["items"].add("item " + std::to_string(i));
  std::string whole;
  serializeJson(doc, whole);

  AsyncWebServerRequest request(HTTP_GET, "/api");
  char buffer[64];
  ChunkWriter writer(&request, buffer, sizeof(buffer));
  serializeJson(doc, writer);
  writer.finish();
  EXPECT_EQ(request.response_body, whole);
  EXPECT_LE(request.response_largest_print, sizeof(buffer));
  // A whole number of buffers comes in that many pieces, a part of one in one more.
  EXPECT_GE(request.response_prints, (whole.size() + sizeof(buffer) - 1) / sizeof(buffer));
}

// Text around a serialized document goes out the same way, in the order written.
TEST(ChunkWriter, WritesTextBetweenDocuments) {
  AsyncWebServerRequest request(HTTP_GET, "/api");
  char buffer[8];
  ChunkWriter writer(&request, buffer, sizeof(buffer));
  JsonDocument doc;
  doc["a"] = 1;
  writer.write(R"({"list":[)");
  serializeJson(doc, writer);
  writer.write(",");
  serializeJson(doc, writer);
  writer.write("]}");
  writer.finish();
  EXPECT_EQ(request.response_body, R"({"list":[{"a":1},{"a":1}]})");
}

// A status line other than 200 is the answer's code; the body is sent the same way.
TEST(ChunkWriter, SendsTheStatusItIsGiven) {
  AsyncWebServerRequest request(HTTP_GET, "/api");
  char buffer[32];
  ChunkWriter writer(&request, buffer, sizeof(buffer), "400 Bad Request");
  writer.write(R"({"success":false})");
  writer.finish();
  EXPECT_EQ(request.response_code, 400);
  EXPECT_EQ(request.response_body, R"({"success":false})");
}

// Nothing written is an empty body, with no empty piece sent for it.
TEST(ChunkWriter, AnEmptyBodySendsNoPiece) {
  AsyncWebServerRequest request(HTTP_GET, "/api");
  char buffer[8];
  ChunkWriter writer(&request, buffer, sizeof(buffer));
  writer.finish();
  EXPECT_EQ(request.responses, 1);
  EXPECT_EQ(request.response_body, "");
  EXPECT_EQ(request.response_prints, 0u);
}

}  // namespace esphome::chunk_writer::testing
