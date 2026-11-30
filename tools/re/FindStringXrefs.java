// List strings matching substrings, their references, the containing function,
// and optionally the decompiled C of those functions.  Read-only.
// Usage: FindStringXrefs.java "Pair,Discov" [decompile]
// @category Ioniq5
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.program.model.listing.Data;
import ghidra.program.model.listing.DataIterator;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.Reference;
import java.util.LinkedHashSet;
import java.util.Set;

public class FindStringXrefs extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length == 0) { println("usage: FindStringXrefs.java pat1,pat2 [,decompile]"); return; }
        String[] pats = args[0].split(",");
        boolean decomp = args.length > 1 && args[1].equals("decompile");
        Set<Function> fns = new LinkedHashSet<>();
        DataIterator it = currentProgram.getListing().getDefinedData(true);
        int hits = 0;
        while (it.hasNext()) {
            Data d = it.next();
            Object v = d.getValue();
            if (!(v instanceof String)) continue;
            String s = (String) v;
            boolean match = false;
            for (String p : pats) { if (s.contains(p)) { match = true; break; } }
            if (!match) continue;
            hits++;
            println("STRING " + d.getAddress() + " : " + s.replace("\n", " "));
            Reference[] refs = getReferencesTo(d.getAddress());
            for (Reference r : refs) {
                Function f = getFunctionContaining(r.getFromAddress());
                println("   ref " + r.getFromAddress() + " in " + (f == null ? "(no function)" : f.getName() + " @" + f.getEntryPoint()));
                if (f != null) fns.add(f);
            }
        }
        println("string hits: " + hits + ", functions: " + fns.size());
        if (!decomp) return;
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        for (Function f : fns) {
            DecompileResults res = di.decompileFunction(f, 120, monitor);
            println("===== " + f.getName() + " @ " + f.getEntryPoint());
            if (res != null && res.getDecompiledFunction() != null)
                println(res.getDecompiledFunction().getC());
            else
                println("(decompile failed)");
        }
    }
}
