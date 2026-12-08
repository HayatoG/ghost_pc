// Cria funcoes nos vaos de .text que a analise automatica nao alcancou (regra geral, sem enderecos fixos)
// e relata, pelos corpos das funcoes, quanto codigo nao nulo ficou de fora.
//@category PS2
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.address.AddressRange;
import ghidra.program.model.address.AddressSet;
import ghidra.program.model.listing.Function;
import ghidra.program.model.mem.MemoryBlock;

public class CreateGapFunctions extends GhidraScript {
    private AddressSet openText() {
        MemoryBlock text = getMemoryBlock(".text");
        AddressSet open = new AddressSet(text.getStart(), text.getEnd());
        for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
            open.delete(f.getBody());
        }
        return open;
    }

    @Override
    public void run() throws Exception {
        int total = 0;
        int created;
        do {
            created = 0;
            for (AddressRange gap : openText()) {
                Address at = gap.getMinAddress();
                while (at.compareTo(gap.getMaxAddress()) < 0 && getInt(at) == 0) {
                    at = at.add(4);
                }
                if (at.compareTo(gap.getMaxAddress()) >= 0 || getFunctionContaining(at) != null) {
                    continue;
                }
                if (getInstructionAt(at) == null) {
                    disassemble(at);
                }
                if (getInstructionAt(at) != null && createFunction(at, null) != null) {
                    created++;
                }
            }
            total += created;
        } while (created > 0 && !monitor.isCancelled());

        long nonzeroWords = 0;
        for (AddressRange gap : openText()) {
            for (Address at = gap.getMinAddress(); at.compareTo(gap.getMaxAddress()) < 0; at = at.add(4)) {
                if (getInt(at) != 0) {
                    if (nonzeroWords < 10) {
                        println("GAPWORD " + at + " " + String.format("%08x", getInt(at)));
                    }
                    nonzeroWords++;
                }
            }
        }
        println("GAPSUMMARY created=" + total + " uncovered_nonzero_bytes=" + (nonzeroWords * 4));
    }
}
