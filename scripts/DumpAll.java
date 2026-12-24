// writes every function's decompiled text to the file given as argument
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.app.decompiler.parallel.*;
import ghidra.program.model.listing.*;
import ghidra.util.task.TaskMonitor;
import java.io.*;
import java.util.*;
public class DumpAll extends GhidraScript {
  public void run() throws Exception {
    PrintWriter w = new PrintWriter(new FileWriter(getScriptArgs()[0]));
    DecompilerCallback<String> cb = new DecompilerCallback<>(currentProgram, d -> { d.toggleCCode(true); }) {
      public String process(DecompileResults r, TaskMonitor m) {
        Function f = r.getFunction(); DecompiledFunction c = r.getDecompiledFunction();
        return "//// " + f.getEntryPoint() + " " + f.getName() + "\n" + (c == null ? "// failed\n" : c.getC());
      }};
    cb.setTimeout(60);
    List<Function> l = new ArrayList<>(); for (Function f : currentProgram.getFunctionManager().getFunctions(true)) l.add(f);
    for (int i = 0; i < l.size(); i += 500) for (String s : ParallelDecompiler.decompileFunctions(cb, l.subList(i, Math.min(l.size(), i + 500)), monitor)) w.print(s);
    w.close(); cb.dispose(); println("functions: " + l.size());
  }
}
