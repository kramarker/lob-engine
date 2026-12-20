#include "lob/gateway.hpp"

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <type_traits>
#include <variant>

namespace lob {

// ---------------------------------------------------------------- Journal

Journal::Journal(const std::string& path) : file_(std::fopen(path.c_str(), "ab")) {
  if (file_ == nullptr) {
    throw std::runtime_error("cannot open journal: " + path);
  }
}

Journal::~Journal() {
  if (file_ != nullptr) {
    std::fclose(file_);
  }
}

void Journal::append(std::string_view line) {
  // fflush hands the bytes to the OS, which survives a process crash. Surviving power loss would
  // also need fsync (POSIX) / FlushFileBuffers (Windows) per write, at a large latency cost; not
  // done here.
  if (std::fwrite(line.data(), 1, line.size(), file_) != line.size() ||
      std::fputc('\n', file_) == EOF || std::fflush(file_) != 0) {
    throw std::runtime_error("journal write failed");
  }
}

std::vector<std::string> Journal::read_lines(const std::string& path,
                                             bool& torn_tail,
                                             std::uintmax_t& valid_bytes) {
  torn_tail = false;
  valid_bytes = 0;
  std::ifstream in(path, std::ios::binary);
  std::vector<std::string> lines;
  if (!in) {
    return lines;  // no journal yet: fresh start
  }
  std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::size_t start = 0;
  while (start < content.size()) {
    const std::size_t nl = content.find('\n', start);
    if (nl == std::string::npos) {
      torn_tail = true;  // incomplete final write
      break;
    }
    lines.emplace_back(content, start, nl - start);
    start = nl + 1;
  }
  valid_bytes = start;
  return lines;
}

// ---------------------------------------------------------------- Gateway

namespace {

std::string reject(RejectReason r, bool has_id, OrderId id) {
  return std::string("REJECT ") + (has_id ? std::to_string(id) : "-") + ' ' + to_string(r);
}

}  // namespace

std::string Gateway::book_line() const {
  const auto side = [&](Side s, std::optional<Price> px) {
    return px ? std::to_string(*px) + 'x' + std::to_string(book_.quantity_at(s, *px))
              : std::string("-");
  };
  return "BOOK bid=" + side(Side::Buy, book_.best_bid()) +
         " ask=" + side(Side::Sell, book_.best_ask()) +
         " orders=" + std::to_string(book_.resting_order_count());
}

std::vector<std::string> Gateway::apply(const ParseResult& parsed, bool journal_it) {
  std::vector<std::string> out;
