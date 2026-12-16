// Decompile functions at the addresses given as script args (hex); print callers and callees.
// Usage: -postScript Decomp.java <out-file> 1e621a4 1e626a0 ...
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.*;
import java.io.*;
import java.util.*;

public class Decomp extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        PrintWriter out = new PrintWriter(new FileWriter(args[0]));
        DecompInterface d = new DecompInterface();
        d.openProgram(currentProgram);
        FunctionManager fm = currentProgram.getFunctionManager();
        for (int i = 1; i < args.length; i++) {
            Address a = toAddr(Long.parseLong(args[i], 16));
            Function f = fm.getFunctionContaining(a);
            if (f == null) { createFunction(a, null); f = fm.getFunctionAt(a); }
            if (f == null) { out.println("== " + args[i] + ": no function"); continue; }
            out.println("==== " + args[i] + " " + f.getName() + " @" + f.getEntryPoint());
            StringBuilder callers = new StringBuilder();
            for (Function c : f.getCallingFunctions(monitor)) callers.append(c.getEntryPoint()).append(' ');
            out.println("callers: " + callers);
            DecompileResults r = d.decompileFunction(f, 120, monitor);
            out.println(r.decompileCompleted() ? r.getDecompiledFunction().getC() : ("decompile failed: " + r.getErrorMessage()));
        }
        out.close();
    }
}
