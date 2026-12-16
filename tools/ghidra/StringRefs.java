// For each string given (exact match), list the functions that reference it.
// Usage: -postScript StringRefs.java <out-file> "Step Sequencer" "Track FX Rack" ...
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.address.*;
import ghidra.program.util.*;
import java.io.*;

public class StringRefs extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        PrintWriter out = new PrintWriter(new FileWriter(args[0]));
        for (int i = 1; i < args.length; i++) {
            out.println("== \"" + args[i] + "\"");
            for (Data s : DefinedStringIterator.forProgram(currentProgram)) {
                Object v = s.getValue();
                if (v == null || !args[i].equals(v.toString())) continue;
                for (Reference ref : getReferencesTo(s.getAddress())) {
                    Function f = getFunctionContaining(ref.getFromAddress());
                    out.println("   " + s.getAddress() + " <- " + ref.getFromAddress() + " in " + (f == null ? "?" : f.getName() + "@" + f.getEntryPoint()));
                }
            }
        }
        out.close();
    }
}
