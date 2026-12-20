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
  std::visit(
      [&](const auto& cmd) {
        using T = std::decay_t<decltype(cmd)>;
        if constexpr (std::is_same_v<T, EmptyLine>) {
          // nothing to do
        } else if constexpr (std::is_same_v<T, ParseError>) {
          out.push_back(reject(cmd.reason, cmd.has_id, cmd.id));
        } else if constexpr (std::is_same_v<T, BookCommand>) {
          out.push_back(book_line());
        } else if constexpr (std::is_same_v<T, CancelCommand>) {
          // The book has no "is resting?" query, so a cancel is journaled just after it succeeds.
          // That is still safe: a crash between the two loses a cancel that was never acknowledged,
          // and a failed journal write throws, which the CLI treats as fatal (restart rebuilds from
          // the journal).
          if (!book_.cancel(cmd.id)) {
            out.push_back(reject(RejectReason::UnknownId, true, cmd.id));
            return;
          }
          if (journal_it && journal_)
            journal_->append(format_command(cmd));
          out.push_back("CANCELED " + std::to_string(cmd.id));
        } else if constexpr (std::is_same_v<T, NewCommand>) {
          const Order& o = cmd.order;
          if (used_ids_.contains(o.id)) {
            out.push_back(reject(RejectReason::DuplicateId, true, o.id));
            return;
          }
          // Write-ahead: the command is durable before any effect is reported.
          if (journal_it && journal_)
            journal_->append(format_command(cmd));
          used_ids_.insert(o.id);

          const std::vector<Fill> fills = book_.submit(o);
          Quantity filled = 0;
          for (const Fill& f : fills) {
            filled += f.quantity;
            out.push_back("FILL " + std::to_string(f.taker_id) + ' ' + std::to_string(f.maker_id) +
                          ' ' + std::to_string(f.price) + ' ' + std::to_string(f.quantity));
          }
          const Quantity leaves = o.quantity - filled;
          const std::string id = std::to_string(o.id);
          if (leaves == 0) {
            out.push_back("ACK " + id + " FILLED");
          } else if (o.tif == TimeInForce::FOK) {
            out.push_back("ACK " + id + " KILLED " + std::to_string(leaves));
          } else if (o.type == OrderType::Limit && o.tif == TimeInForce::GTC) {
            out.push_back("ACK " + id + " RESTING " + std::to_string(leaves));
          } else {
            out.push_back("ACK " + id + " EXPIRED " + std::to_string(leaves));
          }
        }
      },
      parsed);
  return out;
}

std::vector<std::string> Gateway::handle(std::string_view line) {
  return apply(parse_command(line), /*journal_it=*/true);
}

ReplayStats Gateway::replay(const std::string& journal_path) {
  ReplayStats stats;
  std::uintmax_t valid_bytes = 0;
  const std::vector<std::string> lines =
      Journal::read_lines(journal_path, stats.torn_tail, valid_bytes);
  if (stats.torn_tail) {
    std::filesystem::resize_file(journal_path, valid_bytes);
  }
  for (const std::string& line : lines) {
    const std::vector<std::string> out = apply(parse_command(line), /*journal_it=*/false);
    for (const std::string& r : out) {
      if (r.rfind("REJECT", 0) == 0) {
        throw std::runtime_error("journal replay rejected '" + line + "': " + r);
      }
    }
    ++stats.commands;
  }
  return stats;
}

}  // namespace lob
