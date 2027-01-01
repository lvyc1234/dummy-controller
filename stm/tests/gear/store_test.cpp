#include "../../firmware/Robot/instances/gear_store.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>

#ifdef NDEBUG
#error "Enable assertions when testing the gear store"
#endif

using gear::Stored;
using gear::Config;
namespace flash = gear::store;

static void reset() { flash::simulated() = flash::HostFlash{}; }
static void check_equal(const Config& a, const Config& b) {
    assert(a.revision == b.revision);
    for (unsigned j = 0; j < 6; ++j) assert(a.axis[j] == b.axis[j]);
}
static void check_fault() {
    Config output{5, {9, 8, 7, 6, 5, 4}};
    assert(gear::load(output) == Stored::Fault);
    check_equal(output, Config{});
    auto& f = flash::simulated();
    const auto copy = f;
    for (unsigned rev : {1u, 2u, 3u}) {
        Config c;
        c.revision = rev;
        assert(!gear::save(c));
    }
    assert(f.locked && std::equal(f.data, f.data + flash::words, copy.data));
}
static void normal() {
    Config c;
    assert(gear::load(c) == Stored::Empty);
    check_equal(c, Config{});
    assert(c.revision == 0 && c.axis[5] == -30);
    assert(!gear::save(c));
    for (unsigned j = 0; j < 6; ++j) {
        for (int wrong : {0, -101, 101, -32768, 32767}) {
            Config bad;
            bad.revision = 1;
            bad.axis[j] = int16_t(wrong);
            assert(!gear::valid(bad) && !gear::save(bad));
        }
    }
    assert(gear::load(c) == Stored::Empty);
    c.revision = 1;
    assert(gear::save(c));
    Config out;
    assert(gear::load(out) == Stored::Valid);
    check_equal(c, out);
    // CRC independently computed with zlib over struct.pack('<II6hI',...).
    assert(flash::read(6) == 0x30752e40u);
    assert(!gear::save(c));
    c.revision = 3;
    assert(!gear::save(c));
    c.revision = UINT32_MAX;
    assert(!gear::save(c));
    Config custom{2, {100, -100, -1, -1, 2, 1}};
    assert(gear::save(custom));
    assert(gear::load(out) == Stored::Valid);
    check_equal(custom, out);
    assert(flash::read(6) == 0x30752e40u);
    assert(flash::read(flash::stride + 3) == UINT32_MAX);
    assert(!flash::program(2 * flash::stride, 0)); // locked
    assert(flash::begin());
    assert(!flash::program(0, 0)); // already programmed
    assert(!flash::program(flash::words, 0)); // outside partition
    assert(!flash::program(UINT32_MAX, 0));
    assert(flash::finish());
}

static void power_loss() {
    for (unsigned existing : {0u, 1u}) {
        for (int cut = 0; cut <= 8; ++cut) {
            reset();
            Config c;
            c.revision = 1;
            if (existing) assert(gear::save(c));
            auto& f = flash::simulated();
            const auto before = f;
            f.remaining = cut;
            Config next{existing + 1, {12, 34, 56, 78, 90, 1}};
            const bool ok = gear::save(next);
            assert(ok == (cut == 8) && f.locked);
            assert(std::equal(f.data, f.data + existing * flash::stride, before.data));
            const unsigned untouched = existing * flash::stride + unsigned(cut);
            assert(std::equal(f.data + untouched, f.data + flash::words, before.data + untouched));
            if (!cut) {
                assert(gear::load(next) == (existing ? Stored::Valid : Stored::Empty));
                check_equal(next, existing ? c : Config{});
            } else if (cut < 8) {
                assert(flash::read(existing * flash::stride + 7) == UINT32_MAX);
                check_fault();
            } else {
                assert(gear::load(c) == Stored::Valid);
                check_equal(c, next);
            }
        }
    }
}

static void corruption() {
    reset();
    Config c;
    c.revision = 1;
    assert(gear::save(c));
    c.revision = 2;
    c.axis[5] = -1;
    assert(gear::save(c));
    auto& f = flash::simulated();
    for (unsigned i = 0; i < 2 * flash::stride; ++i) {
        for (unsigned bit = 0; bit < 32; ++bit) {
            f.data[i] ^= 1u << bit;
            check_fault();
            f.data[i] ^= 1u << bit;
        }
    }
    // Reject a well-checksummed but invalid new axis or revision.
    for (unsigned kind : {0u, 1u}) {
        uint32_t record[flash::stride];
        auto bad = c;
        if (kind) bad.axis[2] = 0;
        else bad.revision = 4;
        flash::encode(bad, record);
        std::copy(record, record + flash::stride, f.data + flash::stride);
        check_fault();
    }
    for (unsigned pos : {0u, 3u, flash::words - 1}) {
        reset();
        f.data[pos] = 0x13572468u; // unrelated legacy bytes or a gap
        check_fault();
    }
    // A programming error may return success, so verify before and after commit.
    for (int bad = 0; bad < 8; ++bad) {
        reset();
        f.miswrite = bad;
        c.revision = 1;
        assert(!gear::save(c));
        if (bad < 7) assert(f.data[7] == UINT32_MAX);
        check_fault();
    }
}

static void full() {
    reset();
    Config c;
    for (uint32_t i = 1; i <= flash::capacity; ++i) {
        c.revision = i;
        c.axis[0] = int16_t(i % 100 + 1);
        assert(gear::save(c));
    }
    const auto before = flash::simulated();
    auto extra = c;
    extra.revision++;
    assert(!gear::save(extra));
    const auto& f = flash::simulated();
    assert(std::equal(f.data, f.data + flash::words, before.data));
    assert(gear::load(extra) == Stored::Valid);
    check_equal(c, extra);
}

int main() {
    static_assert(flash::base == 0x080e0000u);
    static_assert(flash::base + flash::words * 4 == 0x080e4000u);
    normal();
    power_loss();
    corruption();
    full();
    std::printf("PASS gear storage: %u slots, 18 power cut cases, 512 bit flips, bad write/readback, bounds and full journal\n", flash::capacity);
}
