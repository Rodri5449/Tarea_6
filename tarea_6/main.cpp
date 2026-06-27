#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

static constexpr uint32_t MEM_SIZE = 0x10000000u;  // 256 MB (flat)
static constexpr uint32_t LOAD_ADDR = 0x00000000u;

static const char* REG_NAMES[32] = {
    "zero", "ra", "sp",  "gp",  "tp", "t0", "t1", "t2",
    "s0",   "s1", "a0",  "a1",  "a2", "a3", "a4", "a5",
    "a6",   "a7", "s2",  "s3",  "s4", "s5", "s6", "s7",
    "s8",   "s9", "s10", "s11", "t3", "t4", "t5", "t6",
};

static constexpr uint32_t PAGE_BITS = 16;
static constexpr uint32_t PAGE_SIZE = 1u << PAGE_BITS;  // 64 KB por página
static constexpr uint32_t NUM_PAGES = MEM_SIZE / PAGE_SIZE;

struct Memory {
    std::vector<uint8_t*> pages;

    Memory() : pages(NUM_PAGES, nullptr) {}

    ~Memory() {
        for (auto* p : pages)
            if (p)
                delete[] p;
    }

    uint8_t* getPage(uint32_t addr, bool alloc = true) {
        uint32_t idx = addr >> PAGE_BITS;
        if (idx >= NUM_PAGES)
            return nullptr;
        if (!pages[idx]) {
            if (!alloc)
                return nullptr;
            pages[idx] = new uint8_t[PAGE_SIZE]();
        }
        return pages[idx];
    }

    uint8_t read8(uint32_t addr) {
        uint8_t* p = getPage(addr, false);
        if (!p)
            return 0;
        return p[addr & (PAGE_SIZE - 1)];
    }

    uint16_t read16(uint32_t addr) { return (uint16_t)read8(addr) | ((uint16_t)read8(addr + 1) << 8); }

    uint32_t read32(uint32_t addr) {
        return (uint32_t)read8(addr) | ((uint32_t)read8(addr + 1) << 8) |
               ((uint32_t)read8(addr + 2) << 16) | ((uint32_t)read8(addr + 3) << 24);
    }

    void write8(uint32_t addr, uint8_t v) {
        uint8_t* p = getPage(addr);
        if (p)
            p[addr & (PAGE_SIZE - 1)] = v;
    }

    void write16(uint32_t addr, uint16_t v) {
        write8(addr, v & 0xFF);
        write8(addr + 1, (v >> 8) & 0xFF);
    }

    void write32(uint32_t addr, uint32_t v) {
        write8(addr, v & 0xFF);
        write8(addr + 1, (v >> 8) & 0xFF);
        write8(addr + 2, (v >> 16) & 0xFF);
        write8(addr + 3, (v >> 24) & 0xFF);
    }

    bool load(const std::string& path, uint32_t base) {
        std::ifstream f(path, std::ios::binary);
        if (!f.is_open())
            return false;
        f.seekg(0, std::ios::end);
        size_t sz = (size_t)f.tellg();
        f.seekg(0);
        std::vector<uint8_t> buf(sz);
        f.read((char*)buf.data(), sz);
        for (size_t i = 0; i < sz; i++)
            write8(base + (uint32_t)i, buf[i]);
        return true;
    }
};

static inline int32_t sext(uint32_t v, int bits) {
    int shift = 32 - bits;
    return (int32_t)(v << shift) >> shift;
}

static inline uint32_t immI(uint32_t ins) {
    return (uint32_t)sext(ins >> 20, 12);
}

static inline uint32_t immS(uint32_t ins) {
    return (uint32_t)sext(((ins >> 25) << 5) | ((ins >> 7) & 0x1F), 12);
}

static inline uint32_t immB(uint32_t ins) {
    return (uint32_t)sext((((ins >> 31) & 1) << 12) | (((ins >> 7) & 1) << 11) |
                              (((ins >> 25) & 0x3F) << 5) | (((ins >> 8) & 0xF) << 1),
                          13);
}

static inline uint32_t immU(uint32_t ins) {
    return ins & 0xFFFFF000u;
}

static inline uint32_t immJ(uint32_t ins) {
    return (uint32_t)sext((((ins >> 31) & 1) << 20) | (((ins >> 12) & 0xFF) << 12) |
                              (((ins >> 20) & 1) << 11) | (((ins >> 21) & 0x3FF) << 1),
                          21);
}

static std::string disasm(uint32_t ins, uint32_t pc) {
    auto rd = (ins >> 7) & 0x1F;
    auto f3 = (ins >> 12) & 0x7;
    auto rs1 = (ins >> 15) & 0x1F;
    auto rs2 = (ins >> 20) & 0x1F;
    auto f7 = (ins >> 25) & 0x7F;
    auto op = ins & 0x7F;

    auto rn = [](uint32_t r) -> std::string { return std::string(REG_NAMES[r]); };
    auto hex = [](uint32_t v) -> std::string {
        std::ostringstream o;
        o << "0x" << std::hex << v;
        return o.str();
    };
    auto imms = [](int32_t v) -> std::string { return std::to_string(v); };

    switch (op) {
        case 0x37:
            return "lui     " + rn(rd) + ", " + hex(immU(ins) >> 12);
        case 0x17:
            return "auipc   " + rn(rd) + ", " + hex(immU(ins) >> 12);
        case 0x6F:
            return "jal     " + rn(rd) + ", " + hex(pc + immJ(ins));
        case 0x67:
            return "jalr    " + rn(rd) + ", " + rn(rs1) + ", " + imms((int32_t)immI(ins));
        case 0x63: {
            static const char* bn[] = {"beq", "bne", "?", "?", "blt", "bge", "bltu", "bgeu"};
            return std::string(bn[f3]) + "     " + rn(rs1) + ", " + rn(rs2) + ", " +
                   hex(pc + immB(ins));
        }
        case 0x03: {
            static const char* ln[] = {"lb", "lh", "lw", "?", "lbu", "lhu"};
            return std::string(ln[f3]) + "      " + rn(rd) + ", " + imms((int32_t)immI(ins)) +
                   "(" + rn(rs1) + ")";
        }
        case 0x23: {
            static const char* sn[] = {"sb", "sh", "sw"};
            return std::string(f3 < 3 ? sn[f3] : "?") + "      " + rn(rs2) + ", " +
                   imms((int32_t)immS(ins)) + "(" + rn(rs1) + ")";
        }
        case 0x13:
            switch (f3) {
                case 0:
                    return "addi    " + rn(rd) + ", " + rn(rs1) + ", " + imms((int32_t)immI(ins));
                case 1:
                    return "slli    " + rn(rd) + ", " + rn(rs1) + ", " + std::to_string(rs2);
                case 2:
                    return "slti    " + rn(rd) + ", " + rn(rs1) + ", " + imms((int32_t)immI(ins));
                case 3:
                    return "sltiu   " + rn(rd) + ", " + rn(rs1) + ", " + imms((int32_t)immI(ins));
                case 4:
                    return "xori    " + rn(rd) + ", " + rn(rs1) + ", " + imms((int32_t)immI(ins));
                case 5:
                    return (f7 == 0x20 ? "srai    " : "srli    ") + rn(rd) + ", " + rn(rs1) +
                           ", " + std::to_string(rs2);
                case 6:
                    return "ori     " + rn(rd) + ", " + rn(rs1) + ", " + imms((int32_t)immI(ins));
                case 7:
                    return "andi    " + rn(rd) + ", " + rn(rs1) + ", " + imms((int32_t)immI(ins));
            }
            break;
        case 0x33:
            switch (f3) {
                case 0:
                    return (f7 == 0x20 ? "sub     " : "add     ") + rn(rd) + ", " + rn(rs1) +
                           ", " + rn(rs2);
                case 1:
                    return "sll     " + rn(rd) + ", " + rn(rs1) + ", " + rn(rs2);
                case 2:
                    return "slt     " + rn(rd) + ", " + rn(rs1) + ", " + rn(rs2);
                case 3:
                    return "sltu    " + rn(rd) + ", " + rn(rs1) + ", " + rn(rs2);
                case 4:
                    return "xor     " + rn(rd) + ", " + rn(rs1) + ", " + rn(rs2);
                case 5:
                    return (f7 == 0x20 ? "sra     " : "srl     ") + rn(rd) + ", " + rn(rs1) +
                           ", " + rn(rs2);
                case 6:
                    return "or      " + rn(rd) + ", " + rn(rs1) + ", " + rn(rs2);
                case 7:
                    return "and     " + rn(rd) + ", " + rn(rs1) + ", " + rn(rs2);
            }
            break;
        case 0x73:
            if (ins == 0x00000073)
                return "ecall";
            if (ins == 0x00100073)
                return "ebreak";
            break;
    }
    return "???     0x" + [&] {
        std::ostringstream o;
        o << std::hex << std::setw(8) << std::setfill('0') << ins;
        return o.str();
    }();
}

struct CPU {
    int32_t regs[32] = {};
    uint32_t pc = 0;
    bool halted = false;
    Memory& mem;
    uint64_t steps = 0;

    explicit CPU(Memory& m) : mem(m) {}

    int32_t getReg(uint32_t r) const { return r == 0 ? 0 : regs[r]; }
    void setReg(uint32_t r, int32_t v) {
        if (r != 0)
            regs[r] = v;
    }

    // Retorna false si hubo error
    bool step() {
        if (halted)
            return false;

        uint32_t ins = mem.read32(pc);
        uint32_t op = ins & 0x7F;
        uint32_t rd = (ins >> 7) & 0x1F;
        uint32_t f3 = (ins >> 12) & 0x7;
        uint32_t rs1 = (ins >> 15) & 0x1F;
        uint32_t rs2 = (ins >> 20) & 0x1F;
        uint32_t f7 = (ins >> 25) & 0x7F;

        int32_t v1 = getReg(rs1);
        int32_t v2 = getReg(rs2);
        uint32_t u1 = (uint32_t)v1;
        uint32_t u2 = (uint32_t)v2;

        uint32_t next_pc = pc + 4;
        bool ok = true;

        switch (op) {
            // LUI
            case 0x37:
                setReg(rd, (int32_t)immU(ins));
                break;
            // AUIPC
            case 0x17:
                setReg(rd, (int32_t)(pc + immU(ins)));
                break;
            // JAL
            case 0x6F:
                setReg(rd, (int32_t)next_pc);
                next_pc = pc + immJ(ins);
                break;
            // JALR
            case 0x67:
                if (f3 == 0) {
                    uint32_t t = next_pc;
                    next_pc = ((uint32_t)(v1 + (int32_t)immI(ins))) & ~1u;
                    setReg(rd, (int32_t)t);
                } else
                    ok = false;
                break;
            // Branches
            case 0x63: {
                bool taken = false;
                switch (f3) {
                    case 0:
                        taken = v1 == v2;
                        break;
                    case 1:
                        taken = v1 != v2;
                        break;
                    case 4:
                        taken = v1 < v2;
                        break;
                    case 5:
                        taken = v1 >= v2;
                        break;
                    case 6:
                        taken = u1 < u2;
                        break;
                    case 7:
                        taken = u1 >= u2;
                        break;
                    default:
                        ok = false;
                }
                if (taken)
                    next_pc = pc + immB(ins);
                break;
            }
            // Loads
            case 0x03: {
                uint32_t addr = (uint32_t)(v1 + (int32_t)immI(ins));
                switch (f3) {
                    case 0:
                        setReg(rd, sext(mem.read8(addr), 8));
                        break;
                    case 1:
                        setReg(rd, sext(mem.read16(addr), 16));
                        break;
                    case 2:
                        setReg(rd, (int32_t)mem.read32(addr));
                        break;
                    case 4:
                        setReg(rd, (int32_t)mem.read8(addr));
                        break;
                    case 5:
                        setReg(rd, (int32_t)mem.read16(addr));
                        break;
                    default:
                        ok = false;
                }
                break;
            }
            // Stores
            case 0x23: {
                uint32_t addr = (uint32_t)(v1 + (int32_t)immS(ins));
                switch (f3) {
                    case 0:
                        mem.write8(addr, (uint8_t)v2);
                        break;
                    case 1:
                        mem.write16(addr, (uint16_t)v2);
                        break;
                    case 2:
                        mem.write32(addr, (uint32_t)v2);
                        break;
                    default:
                        ok = false;
                }
                break;
            }
            // OP-IMM
            case 0x13: {
                int32_t imm = (int32_t)immI(ins);
                uint32_t shamt = (uint32_t)(ins >> 20) & 0x1F;
                switch (f3) {
                    case 0:
                        setReg(rd, v1 + imm);
                        break;
                    case 1:
                        setReg(rd, v1 << shamt);
                        break;
                    case 2:
                        setReg(rd, v1 < imm ? 1 : 0);
                        break;
                    case 3:
                        setReg(rd, u1 < (uint32_t)imm ? 1 : 0);
                        break;
                    case 4:
                        setReg(rd, v1 ^ imm);
                        break;
                    case 5:
                        setReg(rd, f7 == 0x20 ? (v1 >> shamt) : (int32_t)(u1 >> shamt));
                        break;
                    case 6:
                        setReg(rd, v1 | imm);
                        break;
                    case 7:
                        setReg(rd, v1 & imm);
                        break;
                }
                break;
            }
            // OP
            case 0x33: {
                uint32_t shamt = u2 & 0x1F;
                switch (f3) {
                    case 0:
                        setReg(rd, f7 == 0x20 ? v1 - v2 : v1 + v2);
                        break;
                    case 1:
                        setReg(rd, v1 << shamt);
                        break;
                    case 2:
                        setReg(rd, v1 < v2 ? 1 : 0);
                        break;
                    case 3:
                        setReg(rd, u1 < u2 ? 1 : 0);
                        break;
                    case 4:
                        setReg(rd, v1 ^ v2);
                        break;
                    case 5:
                        setReg(rd, f7 == 0x20 ? (v1 >> shamt) : (int32_t)(u1 >> shamt));
                        break;
                    case 6:
                        setReg(rd, v1 | v2);
                        break;
                    case 7:
                        setReg(rd, v1 & v2);
                        break;
                }
                break;
            }
            // SYSTEM
            case 0x73:
                if (ins == 0x00000073) {
                    handleEcall();
                } else if (ins == 0x00100073) {
                    std::cout << "[ebreak en PC=0x" << std::hex << pc << "]\n";
                    halted = true;
                } else {
                    ok = false;
                }
                break;
            default:
                ok = false;
        }

        if (!ok) {
            std::cout << "[error] instruccion desconocida 0x" << std::hex << std::setw(8)
                      << std::setfill('0') << ins << " en PC=0x" << pc << "\n";
            halted = true;
            return false;
        }

        pc = next_pc;
        regs[0] = 0;
        steps++;
        return true;
    }

    void handleEcall() {
        int32_t sysnum = getReg(17);  // a7
        switch (sysnum) {
            case 1:
                std::cout << getReg(10);
                break;
            case 4: {
                uint32_t addr = (uint32_t)getReg(10);
                while (uint8_t c = mem.read8(addr++))
                    std::cout << (char)c;
                break;
            }
            case 10:
                std::cout << "\n[exit a0=" << getReg(10) << "]\n";
                halted = true;
                break;
            case 11:
                std::cout << (char)getReg(10);
                break;
            case 17:
                std::cout << "\n[exit2 a0=" << getReg(10) << "]\n";
                halted = true;
                break;
            case 34:
                std::cout << "0x" << std::hex << (uint32_t)getReg(10) << std::dec;
                break;
            default:
                std::cout << "[ecall a7=" << sysnum << " no implementado]\n";
        }
    }

    void reset() {
        memset(regs, 0, sizeof(regs));
        pc = 0;
        halted = false;
        steps = 0;
    }
};

static void printRegs(const CPU& cpu) {
    std::cout << "\n  PC = 0x" << std::hex << std::setw(8) << std::setfill('0') << cpu.pc
              << std::dec << "\n";
    for (int i = 0; i < 32; i++) {
        std::cout << "  x" << std::setw(2) << std::setfill('0') << i << " (" << std::setw(4)
                  << std::setfill(' ') << std::left << REG_NAMES[i] << std::right << ") = 0x"
                  << std::hex << std::setw(8) << std::setfill('0') << (uint32_t)cpu.regs[i]
                  << "  (" << std::dec << cpu.regs[i] << ")\n";
    }
}

static void printSingleReg(const CPU& cpu, const std::string& name) {
    // Acepta "x5", "a0", "pc", etc.
    if (name == "pc") {
        std::cout << "  pc = 0x" << std::hex << std::setw(8) << std::setfill('0') << cpu.pc
                  << "\n";
        return;
    }
    for (int i = 0; i < 32; i++) {
        std::string xi = "x" + std::to_string(i);
        if (name == xi || name == REG_NAMES[i]) {
            std::cout << "  " << name << " = 0x" << std::hex << std::setw(8) << std::setfill('0')
                      << (uint32_t)cpu.regs[i] << "  (" << std::dec << cpu.regs[i] << ")\n";
            return;
        }
    }
    std::cout << "  [registro desconocido: " << name << "]\n";
}

static void printMem(Memory& mem, uint32_t from, uint32_t to) {
    std::cout << "  Memoria (0x" << std::hex << from << " - 0x" << to << "):\n";
    for (uint32_t a = from; a <= to; a += 4) {
        uint32_t v = mem.read32(a);
        std::cout << "    0x" << std::setw(8) << std::setfill('0') << a << "  " << std::setw(8)
                  << std::setfill('0') << v << "  (" << std::dec << (int32_t)v << ")\n";
    }
}

static void printDisasm(Memory& mem, uint32_t from, uint32_t count) {
    std::cout << "\n";
    for (uint32_t i = 0; i < count; i++) {
        uint32_t addr = from + i * 4;
        uint32_t ins = mem.read32(addr);
        std::cout << "  0x" << std::hex << std::setw(8) << std::setfill('0') << addr << "  "
                  << std::setw(8) << std::setfill('0') << ins << "  " << disasm(ins, addr) << "\n";
    }
    std::cout << std::dec;
}

static void printHelp() {
    std::cout << R"(
  Comandos disponibles:
    step  [N]          Ejecutar N instrucciones (default 1).
                       N <= 20: muestra cada instruccion. N > 20: muestra resumen.
    run   [max]        Ejecutar hasta halt/ebreak/bucle-infinito.
                       max = limite de pasos (default 10000000).
                       Se detiene solo si el PC deja de avanzar (bucle detectado).
    pc                 Mostrar PC actual
    regs               Mostrar todos los registros
    reg   <nombre>     Mostrar un registro (ej: reg a0, reg x5, reg pc)
    mem   <hex> [hex]  Mostrar memoria desde addr [hasta addr2]
    disasm <hex> [N]   Desensamblar N instrucciones desde addr (default 8)
    reset              Reiniciar CPU (conserva memoria)
    load  <archivo>    Cargar binario (resetea CPU)
    status             Mostrar PC, estado y pasos ejecutados
    help               Mostrar esta ayuda
    exit / quit        Salir
)";
}

static bool parseHex(const std::string& s, uint32_t& out) {
    try {
        out = (uint32_t)std::stoul(s, nullptr, 16);
        return true;
    } catch (...) {
        return false;
    }
}

int main(int argc, char** argv) {
    Memory mem;
    CPU cpu(mem);

    std::cout << "=== RISC-V RV32I Simulator ===\n";

    if (argc >= 2) {
        std::string path = argv[1];
        if (!mem.load(path, LOAD_ADDR)) {
            std::cerr << "[error] No se pudo abrir: " << path << "\n";
            return 1;
        }
        std::cout << "\"" << path << "\" cargado en 0x00000000\n";
    } else {
        std::cout << "Uso: " << argv[0] << " <programa.bin>\n";
        std::cout << "O bien, usa el comando 'load <archivo>' en el REPL.\n";
    }

    std::cout << "Escribe 'help' para ver los comandos disponibles.\n\n";

    std::string line;
    while (true) {
        std::cout << "> ";
        if (!std::getline(std::cin, line))
            break;

        // Tokenizar
        std::istringstream iss(line);
        std::vector<std::string> tokens;
        std::string tok;
        while (iss >> tok)
            tokens.push_back(tok);
        if (tokens.empty())
            continue;

        const std::string& cmd = tokens[0];

        // step [N]
        if (cmd == "step" || cmd == "s") {
            int n = 1;
            if (tokens.size() >= 2) {
                try {
                    n = std::stoi(tokens[1]);
                } catch (...) {
                    n = 1;
                }
            }
            if (cpu.halted) {
                std::cout << "  CPU detenida. Usa 'reset' para reiniciar.\n";
                continue;
            }
            bool verbose = (n <= 20);  // solo imprimir instruccion si N es pequeño
            int executed = 0;
            for (int i = 0; i < n && !cpu.halted; i++) {
                uint32_t this_pc = cpu.pc;
                uint32_t ins = mem.read32(this_pc);
                if (verbose) {
                    std::cout << "  [" << std::dec << cpu.steps + 1 << "] 0x" << std::hex
                              << std::setw(8) << std::setfill('0') << this_pc << "  "
                              << disasm(ins, this_pc) << "\n";
                }
                cpu.step();
                executed++;
                // Detectar bucle infinito (PC = mismo lugar)
                if (!cpu.halted && cpu.pc == this_pc) {
                    std::cout << "  [step] Bucle infinito en PC=0x" << std::hex
                              << std::setw(8) << std::setfill('0') << this_pc
                              << std::dec << ". Pausado tras " << executed << " paso(s).\n";
                    break;
                }
            }
            if (!verbose)
                std::cout << "  " << std::dec << executed << " paso(s) ejecutados. PC=0x"
                          << std::hex << std::setw(8) << std::setfill('0') << cpu.pc
                          << std::dec << "\n";
            std::cout << std::dec;
        }

        //run [max_pasos]
        else if (cmd == "run" || cmd == "r") {
            if (cpu.halted) {
                std::cout << "  CPU detenida. Usa 'reset' para reiniciar.\n";
                continue;
            }
            // Limite opcional; default 10 millones para no colgarse
            uint64_t max_steps = 10000000ULL;
            if (tokens.size() >= 2) {
                try { max_steps = (uint64_t)std::stoull(tokens[1]); } catch (...) {}
            }
            std::cout << "  Ejecutando (max " << max_steps << " pasos, Ctrl+C para abortar)...\n";
            uint64_t start = cpu.steps;
            uint32_t loop_count = 0;
            while (!cpu.halted && (cpu.steps - start) < max_steps) {
                uint32_t cur_pc = cpu.pc;
                cpu.step();
                // Detectar bucle infinito: PC no avanzó (salta a sí mismo)
                if (!cpu.halted && cpu.pc == cur_pc) {
                    loop_count++;
                    if (loop_count >= 3) {
                        std::cout << "  [run] Bucle infinito detectado en PC=0x"
                                  << std::hex << std::setw(8) << std::setfill('0') << cpu.pc
                                  << std::dec << ". Pausado.\n";
                        break;
                    }
                } else {
                    loop_count = 0;
                }
            }
            uint64_t executed = cpu.steps - start;
            if (!cpu.halted && loop_count < 3 && executed >= max_steps)
                std::cout << "  [run] Limite de " << max_steps << " pasos alcanzado. Pausado.\n";
            std::cout << "  Pasos ejecutados: " << executed
                      << "  Total: " << cpu.steps
                      << "  PC: 0x" << std::hex << std::setw(8) << std::setfill('0') << cpu.pc
                      << std::dec << "\n";
        }

        // pc
        else if (cmd == "pc") {
            std::cout << "  pc = 0x" << std::hex << std::setw(8) << std::setfill('0') << cpu.pc
                      << std::dec << "\n";
        }

        // regs
        else if (cmd == "regs") {
            printRegs(cpu);
        }

        // reg <nombre>
        else if (cmd == "reg") {
            if (tokens.size() < 2) {
                std::cout << "  Uso: reg <nombre>  (ej: reg a0, reg x5, reg pc)\n";
            } else {
                for (size_t i = 1; i < tokens.size(); i++)
                    printSingleReg(cpu, tokens[i]);
            }
        }

        // mem <hex> [hex]
        else if (cmd == "mem") {
            if (tokens.size() < 2) {
                std::cout << "  Uso: mem <addr_hex> [addr_fin_hex]\n";
                continue;
            }
            uint32_t from = 0, to = 0;
            if (!parseHex(tokens[1], from)) {
                std::cout << "  Direccion invalida.\n";
                continue;
            }
            to = (tokens.size() >= 3 && parseHex(tokens[2], to)) ? to : from + 0x1C;
            printMem(mem, from, to);
        }

        // disasm <hex> [N]
        else if (cmd == "disasm" || cmd == "d") {
            uint32_t addr = cpu.pc;
            uint32_t count = 8;
            if (tokens.size() >= 2)
                parseHex(tokens[1], addr);
            if (tokens.size() >= 3) {
                try {
                    count = (uint32_t)std::stoul(tokens[2]);
                } catch (...) {}
            }
            printDisasm(mem, addr, count);
        }

        // reset
        else if (cmd == "reset") {
            cpu.reset();
            std::cout << "  CPU reiniciada (memoria conservada).\n";
        }

        // load <archivo>
        else if (cmd == "load") {
            if (tokens.size() < 2) {
                std::cout << "  Uso: load <archivo.bin>\n";
                continue;
            }
            std::string path = tokens[1];
            if (!mem.load(path, LOAD_ADDR)) {
                std::cout << "  [error] No se pudo abrir: " << path << "\n";
            } else {
                cpu.reset();
                std::cout << "  \"" << path << "\" cargado en 0x00000000\n";
            }
        }

        // status
        else if (cmd == "status") {
            std::cout << "  PC      = 0x" << std::hex << std::setw(8) << std::setfill('0')
                      << cpu.pc << "\n";
            std::cout << "  Estado  = " << (cpu.halted ? "DETENIDO" : "activo") << "\n";
            std::cout << "  Pasos   = " << std::dec << cpu.steps << "\n";
        }

        // help
        else if (cmd == "help" || cmd == "h") {
            printHelp();
        }

        // exit
        else if (cmd == "exit" || cmd == "quit" || cmd == "q") {
            std::cout << "  Hasta luego.\n";
            break;
        }

        else {
            std::cout << "  Comando desconocido: '" << cmd << "'. Escribe 'help'.\n";
        }
    }

    return 0;
}
