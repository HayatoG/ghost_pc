// Emite, com o tradutor do lifter fixado, uma funcao C++ por palavra de instrucao lida de stdin.
#include "ps2recomp/code_generator.h"
#include "ps2recomp/r5900_decoder.h"
#include "ps2recomp/types.h"
#include <iostream>
#include <string>
#include <vector>

int main()
{
    const std::vector<ps2recomp::Symbol> symbols;
    const std::vector<ps2recomp::Section> sections;
    ps2recomp::CodeGenerator generator(symbols, sections);
    ps2recomp::R5900Decoder decoder;
    std::string table;
    unsigned word = 0;
    int count = 0;
    while (std::cin >> std::hex >> word)
    {
        const auto inst = decoder.decodeInstruction(0x100000u, word, false);
        std::cout << "static void op_" << count << "(uint8_t* rdram, R5900Context* ctx, PS2Runtime* runtime)\n{\n    "
                  << generator.translateInstruction(inst) << "\n}\n";
        table += "op_" + std::to_string(count) + ",";
        ++count;
    }
    std::cout << "using Op = void (*)(uint8_t*, R5900Context*, PS2Runtime*);\nstatic const Op kOps[] = {" << table << "};\n";
}
