/*
* Testy POSIX dla natywnego portu: mapowanie plikow i inotify.
*
* Testy nie wymagaja RTX Runtime ani Vulkan - sprawdzaja wylacznie warstwe
* systemowa (util_posix_file, util_inotify_watcher), na ktorej opieraja sie
* AssetDataManager i FileWatch.
*/
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <cstring>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/inotify.h>
#include <unistd.h>

#include "util/util_inotify_watcher.h"
#include "util/util_posix_file.h"

namespace fs = std::filesystem;

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool condition, const char* what, const char* file, int line) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("FAIL %s:%d  %s\n", file, line, what);
  }
}

#define CHECK(expr) check((expr), #expr, __FILE__, __LINE__)

fs::path makeTempDir(const char* tag) {
  static std::atomic<int> counter{0};
  fs::path dir = fs::temp_directory_path()
    / ("dxvk-posix-test-" + std::string(tag) + "-" + std::to_string(::getpid())
       + "-" + std::to_string(counter.fetch_add(1)));
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  return dir;
}

void writeFile(const fs::path& path, const std::string& content) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

bool waitFor(const std::function<bool()>& predicate, int timeoutMs) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  while (std::chrono::steady_clock::now() < deadline) {
    if (predicate()) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return predicate();
}

// ---------------------------------------------------------------- MappedFile

void testMappedFileErrors() {
  const fs::path dir = makeTempDir("map-errors");

  dxvk::posix::MappedFile missing;
  std::string error;
  CHECK(missing.mapReadOnly((dir / "nie-ma.txt").c_str(), 0, &error)
        == dxvk::posix::MappedFile::Status::OpenFailed);
  CHECK(!missing.valid());

  const fs::path empty = dir / "pusty.bin";
  writeFile(empty, "");
  dxvk::posix::MappedFile emptyMap;
  CHECK(emptyMap.mapReadOnly(empty.c_str(), 0)
        == dxvk::posix::MappedFile::Status::EmptyFile);

  const fs::path small = dir / "maly.bin";
  writeFile(small, "0123456789");
  dxvk::posix::MappedFile mismatch;
  CHECK(mismatch.mapReadOnly(small.c_str(), 99)
        == dxvk::posix::MappedFile::Status::SizeMismatch);

  dxvk::posix::MappedFile directory;
  CHECK(directory.mapReadOnly(dir.c_str(), 0)
        == dxvk::posix::MappedFile::Status::StatFailed);

  dxvk::posix::MappedFile nullPath;
  CHECK(nullPath.mapReadOnly(nullptr, 0)
        == dxvk::posix::MappedFile::Status::OpenFailed);

  fs::remove_all(dir);
}

void testMappedFileContent() {
  const fs::path dir = makeTempDir("map-content");
  const fs::path file = dir / "dane.bin";

  std::string content(1 << 20, '\0');
  for (size_t i = 0; i < content.size(); ++i) {
    content[i] = static_cast<char>((i * 31 + 7) & 0xFF);
  }
  writeFile(file, content);

  dxvk::posix::MappedFile map;
  CHECK(map.mapReadOnly(file.c_str(), content.size())
        == dxvk::posix::MappedFile::Status::Ok);
  CHECK(map.valid());
  CHECK(map.size() == content.size());
  CHECK(map.data() != nullptr);
  CHECK(std::memcmp(map.data(), content.data(), content.size()) == 0);
  CHECK(std::memcmp(map.data(), content.data(), content.size()) == 0);  // powtorny odczyt

  // Przenoszenie wlasnosci nie moze zwolnic mapowania.
  dxvk::posix::MappedFile moved = std::move(map);
  CHECK(!map.valid());
  CHECK(moved.valid());
  CHECK(std::memcmp(moved.data(), content.data(), content.size()) == 0);

  fs::remove_all(dir);
}

void testMappedFileLarge() {
  const fs::path dir = makeTempDir("map-large");
  const fs::path file = dir / "duzy.bin";

  // 512 MiB zapisane rzadko (dziury), aby test nie zajmowal dysku.
  const uint64_t size = 512ull << 20;
  const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
  CHECK(fd >= 0);
  if (fd >= 0) {
    CHECK(::ftruncate(fd, static_cast<off_t>(size)) == 0);
    const char marker = 'Z';
    CHECK(::pwrite(fd, &marker, 1, static_cast<off_t>(size - 1)) == 1);
    ::close(fd);
  }

  dxvk::posix::MappedFile map;
  CHECK(map.mapReadOnly(file.c_str(), size) == dxvk::posix::MappedFile::Status::Ok);
  CHECK(map.size() == size);
  if (map.valid()) {
    CHECK(map.data()[0] == 0);
    CHECK(map.data()[size - 1] == 'Z');
  }

  fs::remove_all(dir);
}

void testMappedFileConcurrent() {
  const fs::path dir = makeTempDir("map-concurrent");
  const fs::path file = dir / "wspolny.bin";

  std::string content(256 * 1024, 'A');
  for (size_t i = 0; i < content.size(); i += 4096) {
    content[i] = 'B';
  }
  writeFile(file, content);

  std::atomic<int> ok{0};
  std::atomic<int> bad{0};
  std::vector<std::thread> threads;

  for (int t = 0; t < 8; ++t) {
    threads.emplace_back([&] {
      for (int i = 0; i < 200; ++i) {
        dxvk::posix::MappedFile map;
        if (map.mapReadOnly(file.c_str(), content.size())
            == dxvk::posix::MappedFile::Status::Ok
            && std::memcmp(map.data(), content.data(), content.size()) == 0) {
          ok.fetch_add(1);
        } else {
          bad.fetch_add(1);
        }
      }
    });
  }

  for (auto& t : threads) {
    t.join();
  }

  CHECK(bad.load() == 0);
  CHECK(ok.load() == 1600);

  fs::remove_all(dir);
}

void testMappedFileAtomicReplace() {
  const fs::path dir = makeTempDir("map-replace");
  const fs::path file = dir / "asset.dds";

  writeFile(file, std::string(4096, 'X'));

  dxvk::posix::MappedFile oldMap;
  CHECK(oldMap.mapReadOnly(file.c_str(), 4096) == dxvk::posix::MappedFile::Status::Ok);

  // Atomowa podmiana pliku (typowa dla hot reloadu tekstur).
  const fs::path tmp = dir / "asset.dds.tmp";
  writeFile(tmp, std::string(4096, 'Y'));
  CHECK(::rename(tmp.c_str(), file.c_str()) == 0);

  // Stare mapowanie nadal wskazuje na poprzednia zawartosc (POSIX).
  CHECK(oldMap.data()[0] == 'X');

  dxvk::posix::MappedFile newMap;
  CHECK(newMap.mapReadOnly(file.c_str(), 4096) == dxvk::posix::MappedFile::Status::Ok);
  CHECK(newMap.data()[0] == 'Y');

  fs::remove_all(dir);
}

// ------------------------------------------------------- parsowanie inotify

inotify_event* appendEvent(std::vector<char>& buffer, int wd, uint32_t mask, const char* name) {
  const size_t nameLen = name != nullptr ? std::strlen(name) + 1 : 0;
  const size_t offset = buffer.size();
  const size_t eventSize = sizeof(inotify_event) + nameLen;
  buffer.resize(offset + eventSize, 0);

  auto* event = reinterpret_cast<inotify_event*>(buffer.data() + offset);
  event->wd = wd;
  event->mask = mask;
  event->len = static_cast<uint32_t>(nameLen);
  if (name != nullptr) {
    std::memcpy(event->name, name, nameLen);
  }
  return event;
}

void testParseInotifyBuffer() {
  std::vector<char> buffer;
  appendEvent(buffer, 7, IN_CREATE, "a.dds");
  appendEvent(buffer, 7, IN_CLOSE_WRITE, "a.dds");
  appendEvent(buffer, 9, IN_MOVED_TO, nullptr);

  std::vector<dxvk::posix::InotifyEvent> events;
  size_t consumed = 0;
  const bool complete = dxvk::posix::parseInotifyBuffer(buffer.data(), buffer.size(),
    [&](const dxvk::posix::InotifyEvent& event) { events.push_back(event); }, &consumed);

  CHECK(complete);
  CHECK(consumed == buffer.size());
  CHECK(events.size() == 3);
  if (events.size() == 3) {
    CHECK(events[0].wd == 7 && events[0].name == "a.dds" && events[0].mask == IN_CREATE);
    CHECK(events[1].mask == IN_CLOSE_WRITE && events[1].name == "a.dds");
    CHECK(events[2].wd == 9 && events[2].name.empty());
  }

  // Bufor obciety w polowie naglowka.
  std::vector<char> truncated(buffer.begin(), buffer.begin() + sizeof(inotify_event) - 1);
  events.clear();
  CHECK(!dxvk::posix::parseInotifyBuffer(truncated.data(), truncated.size(),
    [&](const dxvk::posix::InotifyEvent& event) { events.push_back(event); }));
  CHECK(events.empty());

  // Bufor obciety w polowie nazwy: zdarzenie nie moze byc zgloszone.
  std::vector<char> partial;
  appendEvent(partial, 3, IN_CREATE, "dlugaaaa-nazwa.dds");
  partial.resize(partial.size() - 4);
  events.clear();
  CHECK(!dxvk::posix::parseInotifyBuffer(partial.data(), partial.size(),
    [&](const dxvk::posix::InotifyEvent& event) { events.push_back(event); }));
  CHECK(events.empty());

  // Przepełnienie kolejki jadra.
  std::vector<char> overflow;
  appendEvent(overflow, -1, IN_Q_OVERFLOW, nullptr);
  events.clear();
  CHECK(dxvk::posix::parseInotifyBuffer(overflow.data(), overflow.size(),
    [&](const dxvk::posix::InotifyEvent& event) { events.push_back(event); }));
  CHECK(events.size() == 1 && events[0].overflow);

  // Pusty bufor jest poprawny.
  CHECK(dxvk::posix::parseInotifyBuffer(nullptr, 0, nullptr));
}

// ------------------------------------------------------------- InotifyWatcher

void testWatcherLive() {
  const fs::path dir = makeTempDir("watch-live");

  dxvk::posix::InotifyWatcher watcher;
  CHECK(watcher.valid());

  std::mutex mutex;
  std::vector<std::string> seen;

  watcher.setEventCallback([&](const dxvk::posix::InotifyEvent& event) {
    std::lock_guard<std::mutex> lock(mutex);
    seen.push_back(event.name);
  });

  CHECK(watcher.addWatch(dir.string()) >= 0);
  CHECK(watcher.start());

  writeFile(dir / "nowy.dds", "tresc");

  CHECK(waitFor([&] {
    std::lock_guard<std::mutex> lock(mutex);
    return std::find(seen.begin(), seen.end(), "nowy.dds") != seen.end();
  }, 3000));

  // Atomowa podmiana: rename na istniejacy plik.
  const fs::path tmp = dir / "podmiana.tmp";
  writeFile(tmp, "nowa");
  {
    std::lock_guard<std::mutex> lock(mutex);
    seen.clear();
  }
  CHECK(::rename(tmp.c_str(), (dir / "nowy.dds").c_str()) == 0);
  CHECK(waitFor([&] {
    std::lock_guard<std::mutex> lock(mutex);
    return std::find(seen.begin(), seen.end(), "nowy.dds") != seen.end();
  }, 3000));

  // Duza liczba plikow: wszystkie zdarzenia docieraja.
  {
    std::lock_guard<std::mutex> lock(mutex);
    seen.clear();
  }
  for (int i = 0; i < 200; ++i) {
    writeFile(dir / ("plik-" + std::to_string(i) + ".dds"), "x");
  }
  CHECK(waitFor([&] {
    std::lock_guard<std::mutex> lock(mutex);
    return seen.size() >= 200;
  }, 5000));

  watcher.stop();
  watcher.stop();  // idempotentne
  fs::remove_all(dir);
}

void testWatcherRemoveWhileRunning() {
  const fs::path dir = makeTempDir("watch-remove");

  dxvk::posix::InotifyWatcher watcher;
  std::atomic<int> events{0};
  watcher.setEventCallback([&](const dxvk::posix::InotifyEvent&) { events.fetch_add(1); });
  CHECK(watcher.addWatch(dir.string()) >= 0);
  CHECK(watcher.start());

  // Rownolegle dodawanie/usuwanie obserwacji i zapisy plikow nie moze
  // powodowac zwisajacych wskaznikow ani wyscigow.
  std::thread writer([&] {
    for (int i = 0; i < 100; ++i) {
      writeFile(dir / ("r-" + std::to_string(i)), "x");
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  });

  for (int i = 0; i < 100; ++i) {
    CHECK(watcher.addWatch(dir.string()) >= 0);
    watcher.removeAllWatches();
  }

  writer.join();
  watcher.stop();

  // Po usunieciu obserwacji zdarzenia nie sa juz dostarczane.
  const int before = events.load();
  writeFile(dir / "po-usunieciu.dds", "x");
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  CHECK(events.load() == before);

  fs::remove_all(dir);
}

void testWatcherOverflow() {
  const fs::path dir = makeTempDir("watch-overflow");

  dxvk::posix::InotifyWatcher watcher;
  CHECK(watcher.addWatch(dir.string()) >= 0);

  // Nie uruchamiamy watku: kolejka jadra (domyslnie 16384 zdarzenia)
  // zostanie przepelniona i powinno pojawic sie IN_Q_OVERFLOW.
  constexpr int kFiles = 20000;
  for (int i = 0; i < kFiles; ++i) {
    const int fd = ::open((dir / ("o-" + std::to_string(i))).c_str(),
      O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
      ::close(fd);
    }
  }

  std::atomic<int> overflowEvents{0};
  watcher.setEventCallback([&](const dxvk::posix::InotifyEvent& event) {
    if (event.overflow) {
      overflowEvents.fetch_add(1);
    }
  });
  CHECK(watcher.start());

  const bool gotOverflow = waitFor([&] { return overflowEvents.load() > 0; }, 10000);
  if (!gotOverflow) {
    std::printf("INFO: jadro nie zglosilo IN_Q_OVERFLOW (limit kolejki moze byc wiekszy)\n");
  }
  CHECK(watcher.overflowEvents() == static_cast<uint64_t>(overflowEvents.load()));

  watcher.stop();
  fs::remove_all(dir);
}

}

int main() {
  std::printf("== Testy POSIX: MappedFile\n");
  testMappedFileErrors();
  testMappedFileContent();
  testMappedFileLarge();
  testMappedFileConcurrent();
  testMappedFileAtomicReplace();

  std::printf("== Testy POSIX: parsowanie inotify\n");
  testParseInotifyBuffer();

  std::printf("== Testy POSIX: InotifyWatcher\n");
  testWatcherLive();
  testWatcherRemoveWhileRunning();
  testWatcherOverflow();

  std::printf("\nSprawdzen: %d, niepowodzen: %d\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
