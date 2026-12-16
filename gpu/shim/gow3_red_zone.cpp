// The System V red zone on Windows.
//
// The PS4's compiler lets a function that calls nothing keep its locals in the 128 bytes below
// rsp. Windows has no such area: it dispatches an exception on the same stack, right below rsp.
// The renderer write-protects the guest pages the GPU uses, so a plain store to one of them is an
// exception, handled and resumed, and the locals of such a function came back overwritten: a null
// write in a game thread, at random in play (Concrete Genie: the index writer at 0x2c03ca0, then
// the async request pool at 0xdf6860 of 01.07).
//
// At load every such function is given a real frame, in place:
//   - push rbp; mov rbp, rsp  ->  enter 0x80, 0  (the same four bytes), pop rbp -> leave;
//   - with pushes after that: the prologue and the epilogues go through a stub which also moves
//     rsp below the red zone;
//   - without a frame pointer ([rsp - n] only): a stub lowers rsp and calls the body, whose
//     offsets grow by the same amount.
// The functions come from the unwind tables (.eh_frame_hdr) of the game and its modules, so their
// bounds are exact; anything that does not match is left alone. GOW3_RED_ZONE=0: off.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>
#include <Zydis/Zydis.h>

namespace {
constexpr std::int64_t RedZone = 0x80;

struct Instruction {
    std::uint32_t at;
    std::uint8_t size;
};

struct Stubs {
    unsigned char* base;
    std::size_t size;
    std::size_t used = 0;
    unsigned char* Next() const { return base + used; }
    bool Fits(std::size_t bytes) const { return used + bytes <= size; }
    void Put(const void* bytes, std::size_t count) {
        std::memcpy(Next(), bytes, count);
        used += count;
    }
    void Jump(const unsigned char* to) {
        const std::int32_t distance = std::int32_t(to - (Next() + 5));
        Put("\xe9", 1);
        Put(&distance, 4);
    }
};

bool Reaches(const unsigned char* from, const unsigned char* to) {
    const std::int64_t distance = to - from;
    return distance > -0x7fff0000ll && distance < 0x7fff0000ll;
}

void PatchJump(unsigned char* at, std::size_t size, const unsigned char* to) {
    const std::int32_t distance = std::int32_t(to - (at + 5));
    at[0] = 0xe9;
    std::memcpy(at + 1, &distance, 4);
    std::memset(at + 5, 0x90, size - 5);
}

bool IsStackPointer(ZydisRegister reg) {
    return reg == ZYDIS_REGISTER_RSP || reg == ZYDIS_REGISTER_ESP || reg == ZYDIS_REGISTER_SP ||
           reg == ZYDIS_REGISTER_SPL;
}

enum class Result { None, Framed, Stubbed, Frameless };

Result Protect(const ZydisDecoder& decoder, unsigned char* code, std::uint32_t size, Stubs& stubs) {
    static constexpr unsigned char Prologue[] = {0x55, 0x48, 0x89, 0xe5};
    if (size < 8 || std::memcmp(code, Prologue, 4) != 0) {
        return Result::None;
    }
    std::uint32_t at = 4;
    // push rbx / r12..r15 right after the frame pointer.
    unsigned pushes = 0;
    while (at + 2 < size) {
        if (code[at] >= 0x50 && code[at] <= 0x57) {
            at += 1;
        } else if (code[at] == 0x41 && code[at + 1] >= 0x50 && code[at + 1] <= 0x57) {
            at += 2;
        } else {
            break;
        }
        ++pushes;
    }
    const std::uint32_t body = at;
    const std::int64_t saved = 8 * std::int64_t(pushes);

    struct Epilogue {
        std::uint32_t at, frame_pop, end; // the first pop, pop rbp, the byte after it
        bool ret;
    };
    static thread_local std::vector<Epilogue> epilogues;
    static thread_local std::vector<std::uint32_t> targets;
    epilogues.clear();
    targets.clear();
    bool red = false, other_memory = false, indirect = false;
    unsigned pops = 0;
    std::uint32_t first_pop = 0;
    ZydisDecodedInstruction in;
    ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];
    while (at < size) {
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, code + at, size - at, &in, operands))) {
            return Result::None;
        }
        const std::uint32_t next = at + in.length;
        if (in.mnemonic == ZYDIS_MNEMONIC_CALL || in.mnemonic == ZYDIS_MNEMONIC_SYSCALL) {
            return Result::None; // not a leaf: its locals are above rsp
        }
        if (in.mnemonic == ZYDIS_MNEMONIC_POP) {
            if (pops++ == 0) {
                first_pop = at;
            }
            if (operands[0].type != ZYDIS_OPERAND_TYPE_REGISTER) {
                return Result::None;
            }
            if (operands[0].reg.value == ZYDIS_REGISTER_RBP) {
                if (pops != pushes + 1 || in.length != 1) {
                    return Result::None;
                }
                epilogues.push_back({first_pop, at, next, false});
                pops = 0;
            }
            at = next;
            continue;
        }
        if (pops) {
            return Result::None; // pops not followed by pop rbp
        }
        if (in.mnemonic == ZYDIS_MNEMONIC_RET) {
            if (epilogues.empty() || epilogues.back().end != at || in.length != 1) {
                return Result::None;
            }
            epilogues.back().ret = true;
            at = next;
            continue;
        }
        const bool branch = in.meta.branch_type != ZYDIS_BRANCH_TYPE_NONE;
        for (unsigned i = 0; i < in.operand_count; ++i) {
            const auto& operand = operands[i];
            if (operand.type == ZYDIS_OPERAND_TYPE_REGISTER) {
                if (IsStackPointer(operand.reg.value)) {
                    return Result::None; // rsp moves, or its value is used
                }
                if ((operand.actions & ZYDIS_OPERAND_ACTION_MASK_WRITE) &&
                    ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, operand.reg.value) ==
                        ZYDIS_REGISTER_RBP) {
                    return Result::None;
                }
                indirect |= branch && operand.visibility == ZYDIS_OPERAND_VISIBILITY_EXPLICIT;
            } else if (operand.type == ZYDIS_OPERAND_TYPE_MEMORY) {
                indirect |= branch;
                if (IsStackPointer(operand.mem.base)) {
                    return Result::None;
                }
                if (operand.mem.base == ZYDIS_REGISTER_RBP) {
                    const std::int64_t offset = operand.mem.disp.value;
                    if (offset < -(saved + RedZone)) {
                        return Result::None;
                    }
                    red |= offset < -saved;
                } else if (operand.mem.base != ZYDIS_REGISTER_RIP &&
                           operand.mem.type != ZYDIS_MEMOP_TYPE_AGEN &&
                           in.mnemonic != ZYDIS_MNEMONIC_NOP) {
                    other_memory = true;
                }
            } else if (operand.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && branch && operand.imm.is_relative) {
                const std::int64_t target = std::int64_t(next) + operand.imm.value.s;
                if (target > 0 && target < std::int64_t(size)) {
                    targets.push_back(std::uint32_t(target));
                }
            }
        }
        at = next;
    }
    // Only a store or load elsewhere can fault.
    if (!red || !other_memory || epilogues.empty()) {
        return Result::None;
    }
    const auto inside = [&](std::uint32_t from, std::uint32_t to) {
        return std::ranges::any_of(targets, [&](std::uint32_t t) { return t > from && t < to; });
    };
    if (inside(0, body)) {
        return Result::None;
    }
    if (!pushes) {
        static constexpr unsigned char Enter[] = {0xc8, 0x80, 0x00, 0x00}; // enter 0x80, 0
        std::memcpy(code, Enter, 4);
        for (const auto& epilogue : epilogues) {
            code[epilogue.frame_pop] = 0xc9; // leave
        }
        return Result::Framed;
    }
    if (indirect || saved + 8 > 0x80) {
        return Result::None;
    }
    for (const auto& e : epilogues) {
        if (e.end + e.ret - e.at < 5 || inside(e.at, e.end + e.ret)) {
            return Result::None;
        }
    }
    if (!stubs.Fits((epilogues.size() + 1) * 40) || !Reaches(code, stubs.base) ||
        !Reaches(code, stubs.base + stubs.size)) {
        return Result::None;
    }
    unsigned char* stub = stubs.Next();
    stubs.Put(code, body);
    stubs.Put("\x48\x8d\x64\x24\x80", 5); // lea rsp, [rsp - 0x80]
    stubs.Jump(code + body);
    PatchJump(code, body, stub);
    for (const auto& e : epilogues) {
        stub = stubs.Next();
        const unsigned char restore[] = {0x48, 0x8d, 0x65, (unsigned char)(-saved)}; // lea rsp, [rbp - saved]
        stubs.Put(restore, sizeof(restore));
        stubs.Put(code + e.at, e.end + e.ret - e.at);
        if (!e.ret) {
            stubs.Jump(code + e.end);
        }
        PatchJump(code + e.at, e.end + e.ret - e.at, stub);
    }
    return Result::Stubbed;
}

/// No frame pointer, no pushes: the locals are at [rsp - n]. The stub's frame and the return
/// address of its call are 0x78 bytes, which the offsets (one signed byte each) can take.
Result ProtectFrameless(const ZydisDecoder& decoder, unsigned char* code, std::uint32_t size, Stubs& stubs) {
    constexpr std::int64_t Shift = 0x78;
    static thread_local std::vector<std::uint32_t> targets, offsets;
    targets.clear();
    offsets.clear();
    bool other_memory = false, returns = false;
    std::uint32_t moved = 0; // whole instructions at the start that make room for the jump
    bool movable = true;
    ZydisDecodedInstruction in;
    ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];
    for (std::uint32_t at = 0; at < size; at += in.length) {
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, code + at, size - at, &in, operands))) {
            return Result::None;
        }
        if (in.mnemonic == ZYDIS_MNEMONIC_CALL || in.mnemonic == ZYDIS_MNEMONIC_SYSCALL ||
            in.mnemonic == ZYDIS_MNEMONIC_PUSH || in.mnemonic == ZYDIS_MNEMONIC_POP) {
            return Result::None;
        }
        const bool branch = in.meta.branch_type != ZYDIS_BRANCH_TYPE_NONE;
        if (moved < 5) {
            movable &= !branch && in.mnemonic != ZYDIS_MNEMONIC_RET;
        }
        if (in.mnemonic == ZYDIS_MNEMONIC_RET) {
            if (in.length != 1) {
                return Result::None;
            }
            returns = true;
            continue;
        }
        for (unsigned i = 0; i < in.operand_count; ++i) {
            const auto& operand = operands[i];
            if (operand.type == ZYDIS_OPERAND_TYPE_REGISTER) {
                if (IsStackPointer(operand.reg.value) ||
                    (branch && operand.visibility == ZYDIS_OPERAND_VISIBILITY_EXPLICIT)) {
                    return Result::None;
                }
            } else if (operand.type == ZYDIS_OPERAND_TYPE_MEMORY) {
                if (branch) {
                    return Result::None;
                }
                if (IsStackPointer(operand.mem.base)) {
                    const std::int64_t offset = operand.mem.disp.value;
                    if (offset >= 0 || offset < -Shift || in.raw.disp.size != 8 ||
                        in.raw.disp.offset == 0) {
                        return Result::None; // an argument on the stack, or out of reach
                    }
                    if (offsets.empty() || offsets.back() != at + in.raw.disp.offset) {
                        offsets.push_back(at + in.raw.disp.offset);
                    }
                } else if (operand.mem.base == ZYDIS_REGISTER_RIP) {
                    movable &= moved >= 5;
                } else if (operand.mem.type != ZYDIS_MEMOP_TYPE_AGEN && in.mnemonic != ZYDIS_MNEMONIC_NOP) {
                    other_memory = true;
                }
            } else if (operand.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && branch && operand.imm.is_relative) {
                const std::int64_t target = std::int64_t(at) + in.length + operand.imm.value.s;
                if (target <= 0 || target >= std::int64_t(size)) {
                    return Result::None; // a tail call, which may have arguments on the stack
                }
                targets.push_back(std::uint32_t(target));
            }
        }
        if (moved < 5) {
            moved = at + in.length;
        }
    }
    if (offsets.empty() || !other_memory || !returns || !movable || moved < 5 || moved >= size ||
        std::ranges::any_of(targets, [&](std::uint32_t t) { return t < moved; }) || !stubs.Fits(64) ||
        !Reaches(code, stubs.base) || !Reaches(code, stubs.base + stubs.size)) {
        return Result::None;
    }
    for (const std::uint32_t offset : offsets) {
        code[offset] = (unsigned char)(code[offset] + Shift);
    }
    unsigned char* stub = stubs.Next();
    // lea rsp, [rsp - 0x70]; call body; lea rsp, [rsp + 0x70]; ret; body: (flags untouched)
    static constexpr unsigned char Call[] = {0x48, 0x8d, 0x64, 0x24, 0x90, 0xe8, 0x06, 0x00, 0x00,
                                             0x00, 0x48, 0x8d, 0x64, 0x24, 0x70, 0xc3};
    stubs.Put(Call, sizeof(Call));
    stubs.Put(code, moved);
    stubs.Jump(code + moved);
    PatchJump(code, moved, stub);
    return Result::Frameless;
}

template <typename T>
T Read(const unsigned char* at) {
    T value;
    std::memcpy(&value, at, sizeof(value));
    return value;
}
} // namespace

/// image: the loaded game and its modules, still writable. stubs: memory near it.
extern "C" void gow3_protect_red_zone(unsigned char* image, std::size_t size, unsigned char* stub_memory,
                                      std::size_t stub_size) {
    const char* env = std::getenv("GOW3_RED_ZONE");
    if (env && env[0] == '0') {
        std::printf("Red zone: functions left as they are (GOW3_RED_ZONE=0)\n");
        return;
    }
    ZydisDecoder decoder;
    ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
    Stubs stubs{stub_memory, stub_size};
    const char* list = std::getenv("GOW3_RED_ZONE_LIST"); // a file for the functions changed (tests)
    std::FILE* out = list && *list ? std::fopen(list, "w") : nullptr;
    unsigned tables = 0, functions = 0, framed = 0, stubbed = 0, frameless = 0;
    for (std::size_t at = 0; at + 12 <= size; at += 4) {
        // .eh_frame_hdr: version 1, pcrel|sdata4, udata4, datarel|sdata4, then the sorted table.
        if (Read<std::uint32_t>(image + at) != 0x3b031b01u) {
            continue;
        }
        const std::uint64_t count = Read<std::uint32_t>(image + at + 8);
        if (!count || count > (size - at - 12) / 8) {
            continue;
        }
        const auto entry = [&](std::uint64_t i) {
            return std::pair{std::int64_t(at) + Read<std::int32_t>(image + at + 12 + 8 * i),
                             std::int64_t(at) + Read<std::int32_t>(image + at + 16 + 8 * i)};
        };
        bool valid = true;
        for (std::uint64_t i = 0; i < count && valid; ++i) {
            const auto [start, fde] = entry(i);
            valid = start >= 0 && start < std::int64_t(size) && fde >= 0 && fde + 16 <= std::int64_t(size) &&
                    (i == 0 || start >= entry(i - 1).first) &&
                    fde + 8 + Read<std::int32_t>(image + fde + 8) == start; // the entry describes it
        }
        if (!valid) {
            continue;
        }
        ++tables;
        for (std::uint64_t i = 0; i < count; ++i) {
            const auto [start, fde] = entry(i);
            const std::int64_t length = Read<std::uint32_t>(image + fde + 12);
            const std::int64_t limit = i + 1 < count ? entry(i + 1).first : std::int64_t(size);
            if (length <= 0 || start + length > limit) {
                continue;
            }
            ++functions;
            Result result = Protect(decoder, image + start, std::uint32_t(length), stubs);
            if (result == Result::None) {
                result = ProtectFrameless(decoder, image + start, std::uint32_t(length), stubs);
            }
            frameless += result == Result::Frameless;
            framed += result == Result::Framed;
            stubbed += result == Result::Stubbed;
            if (out && result != Result::None) {
                std::fprintf(out, "%llx %d\n", (unsigned long long)start, int(result));
            }
        }
    }
    if (out) {
        std::fclose(out);
    }
    std::printf("Red zone: %u functions given a stack frame (%u through stubs, %zu bytes), of %u in %u modules\n",
                framed + stubbed + frameless, stubbed + frameless, stubs.used, functions, tables);
}
