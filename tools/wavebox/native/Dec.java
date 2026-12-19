// Ghidra headless: -import code.bin -processor ARM:LE:32:Cortex -loader BinaryLoader -loader-baseAddr 0x61600 -noanalysis
//   -postScript Dec.java OUTDIR 0x61751 0x62021   (the module's init and process)
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.lang.RegisterValue;
import java.io.PrintWriter;
import java.math.BigInteger;
public class Dec extends GhidraScript {
  public void run() throws Exception {
    String out = getScriptArgs()[0];
    for (int i = 1; i < getScriptArgs().length; i++) {
      Address a = toAddr(Long.decode(getScriptArgs()[i]) & ~1L);
      currentProgram.getProgramContext().setValue(currentProgram.getRegister("TMode"), a, a, BigInteger.ONE);
      new DisassembleCommand(a, null, true).applyTo(currentProgram, monitor);
      createFunction(a, "entry_" + a);
    }
    analyzeChanges(currentProgram);
    DecompInterface d = new DecompInterface(); d.openProgram(currentProgram);
    try (PrintWriter c = new PrintWriter(out + "/decomp.c"); PrintWriter s = new PrintWriter(out + "/listing.txt")) {
      for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
        DecompileResults r = d.decompileFunction(f, 300, monitor);
        c.println("// " + f.getEntryPoint() + " " + f.getName());
        c.println(r.getDecompiledFunction() == null ? r.getErrorMessage() : r.getDecompiledFunction().getC());
      }
      for (Instruction in : currentProgram.getListing().getInstructions(true)) s.println(in.getAddress() + "  " + in);
    }
  }
}
