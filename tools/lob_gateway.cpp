// lob_gateway: order-entry front end for the matching engine.
//
//   lob_gateway [--journal FILE] [--quiet-replay]
//
// Reads commands from stdin (one per line, see include/lob/protocol.hpp) and writes responses to
// stdout. With --journal, previously journaled commands are replayed first, so the book survives
// restarts. A journal write failure is fatal: the process exits and a restart rebuilds state from
// the journal. Example:
//   printf 'NEW 1 SELL LIMIT GTC 101 5\nNEW 2 BUY LIMIT IOC 101 8\nBOOK\n' | lob_gateway

#include <exception>
#include <iostream>
#include <memory>
#include <string>

#include "lob/gateway.hpp"

int main(int argc, char** argv) {
  std::string journal_path;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--journal" && i + 1 < argc) {
      journal_path = argv[++i];
    } else {
      std::cerr << "usage: lob_gateway [--journal FILE]\n";
      return 2;
    }
  }

  try {
    std::unique_ptr<lob::Gateway> gw;
    if (journal_path.empty()) {
      gw = std::make_unique<lob::Gateway>();
    } else {
      // Replay first (this also trims a torn final line), then open the journal for appending.
      gw = std::make_unique<lob::Gateway>();
      const lob::ReplayStats st = gw->replay(journal_path);
      gw->attach_journal(std::make_unique<lob::Journal>(journal_path));
      std::cerr << "replayed " << st.commands << " journaled commands"
                << (st.torn_tail ? " (ignored a torn final line)" : "") << "; " << gw->book_line()
                << '\n';
    }
    std::string line;
    while (std::getline(std::cin, line)) {
      for (const std::string& out : gw->handle(line)) {
        std::cout << out << '\n';
      }
      std::cout.flush();
    }
  } catch (const std::exception& e) {
    std::cerr << "fatal: " << e.what() << '\n';
    return 1;
  }
  return 0;
}
