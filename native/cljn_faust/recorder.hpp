// Records stereo output to a 32-bit float WAV file. The audio thread copies into
// a ring and never waits; a thread of its own writes the file. If the ring is
// full, whole pieces are left out and counted.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace cfaust
{
  struct recorder
  {
    static constexpr size_t ring_size = size_t(1) << 18; // samples: 2.7 s at 48 kHz
    static constexpr std::uint64_t max_bytes = 4'000'000'000; // WAV sizes are 32 bits

    // Shared
    std::unique_ptr<float[]> ring{ new float[ring_size]{} };
    std::atomic<size_t> head{ 0 }, tail{ 0 };
    std::atomic<bool> on{ false }, busy{ false }, finish{ false }, failed{ false };
    std::atomic<long long> dropped{ 0 }; // frames

    // Control side, guarded by `control`
    std::mutex control;
    std::thread writer;
    std::string path;
    int rate{ 48000 };

    // Writer side; the control side reads it after joining
    std::ofstream file;
    std::uint64_t bytes{ 0 };

    ~recorder() { finish_writer(); }

    // Audio thread: n frames of interleaved stereo.
    void push(float const *s, int n)
    {
      busy.store(true); // with `on`, tells finish_writer when we are out of here
      if(on.load())
      {
        size_t const count = size_t(n) * 2, h = head.load(std::memory_order_relaxed);
        if(h - tail.load(std::memory_order_acquire) + count > ring_size) dropped.fetch_add(n, std::memory_order_relaxed);
        else
        {
          for(size_t i = 0; i < count; ++i) ring[(h + i) % ring_size] = s[i];
          head.store(h + count, std::memory_order_release);
        }
      }
      busy.store(false);
    }

    void put(std::uint32_t v, int size)
    {
      for(int i = 0; i < size; ++i) file.put(char((v >> (8 * i)) & 255));
    }
    void write_header()
    {
      file.seekp(0);
      file.write("RIFF", 4); put(std::uint32_t(36 + bytes), 4); file.write("WAVEfmt ", 8);
      put(16, 4); put(3, 2); put(2, 2); put(std::uint32_t(rate), 4);
      put(std::uint32_t(rate) * 8, 4); put(8, 2); put(32, 2);
      file.write("data", 4); put(std::uint32_t(bytes), 4);
      file.seekp(0, std::ios::end);
    }

    void drain()
    {
      size_t t = tail.load(std::memory_order_relaxed);
      size_t const h = head.load(std::memory_order_acquire);
      while(t != h)
      {
        size_t const at = t % ring_size, n = std::min(h - t, ring_size - at);
        if(!failed && bytes + n * 4 <= max_bytes)
        {
          file.write(reinterpret_cast<char const *>(&ring[at]), std::streamsize(n * 4));
          bytes += n * 4;
        }
        else dropped.fetch_add(static_cast<long long>(n / 2), std::memory_order_relaxed);
        t += n;
        tail.store(t, std::memory_order_release);
      }
      if(!file) failed = true;
    }

    void write_loop()
    {
      int rounds = 0;
      while(!finish.load())
      {
        drain();
        // Keep the header right, so that a crash loses about a second at most.
        if(++rounds % 50 == 0 && !failed) { write_header(); file.flush(); }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
      drain();
      if(!failed) write_header();
      file.close();
      if(!file) failed = true;
    }

    void finish_writer()
    {
      if(!writer.joinable()) return;
      on.store(false);
      while(busy.load()) std::this_thread::yield();
      finish.store(true);
      writer.join();
    }

    void start(std::string const &p, int sample_rate)
    {
      if(writer.joinable()) throw std::runtime_error("already recording to " + path);
      file = std::ofstream{ p, std::ios::binary | std::ios::trunc };
      if(!file) throw std::runtime_error("can't write " + p);
      path = p;
      rate = sample_rate;
      bytes = 0;
      dropped = 0;
      failed = false;
      finish = false;
      tail.store(head.load());
      write_header();
      writer = std::thread{ [this] { write_loop(); } };
      on.store(true);
    }
  };

  inline recorder tape;
}
