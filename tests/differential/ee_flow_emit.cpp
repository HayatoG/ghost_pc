// Emite, com o gerador de FUNCAO do lifter (desvios e delay slots), uma funcao C++ por linha de stdin:
// as palavras da funcao em hexadecimal. O caso i fica em 0x200000 + i * 0x100.
#include "ps2recomp/code_generator.h"
#include "ps2recomp/r5900_decoder.h"
#include "ps2recomp/types.h"
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

int main()
{
    const std::vector<ps2recomp::Symbol> symbols;
    const std::vector<ps2recomp::Section> sections;
    ps2recomp::CodeGenerator generator(symbols, sections);
    ps2recomp::R5900Decoder decoder;
    std::string line, table;
    unsigned count = 0;
    while (std::getline(std::cin, line))
    {
        std::istringstream words(line);
        ps2recomp::Function function{};
        function.name = "flow_" + std::to_string(count);
        function.start = 0x200000u + count * 0x100u;
        std::vector<ps2recomp::Instruction> instructions;
        for (unsigned word = 0; words >> std::hex >> word;)
        {
            const auto address = function.start + static_cast<unsigned>(instructions.size()) * 4u;
            instructions.push_back(decoder.decodeInstruction(address, word, false));
        }
        generator.setRenamedFunctions({{function.start, function.name}});
        function.end = function.start + static_cast<unsigned>(instructions.size()) * 4u;
        std::cout << generator.generateFunction(function, instructions, false) << "\n";
        table += function.name + ",";
        ++count;
    }
    std::cout << "using Flow = void (*)(uint8_t*, R5900Context*, PS2Runtime*);\nstatic const Flow kFlows[] = {" << table << "};\n";
}
