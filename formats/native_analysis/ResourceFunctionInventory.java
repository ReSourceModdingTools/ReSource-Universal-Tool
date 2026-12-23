// Original ReSource static function/reference inventory; never executes target code.
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.util.task.TaskMonitor;
import com.google.gson.Gson;
import java.nio.file.*;
import java.nio.charset.StandardCharsets;
import java.io.*;
import java.util.*;

public class ResourceFunctionInventory {
 public void export(Program program, TaskMonitor monitor, String[] args) throws Exception {
  Path out=Paths.get(args[0]);Files.createDirectories(out);Gson gson=new Gson();int count=0;
  try(BufferedWriter writer=Files.newBufferedWriter(out.resolve("strings.jsonl"),StandardCharsets.UTF_8)) {
   DataIterator data=program.getListing().getDefinedData(true);
   while(data.hasNext()) {Data value=data.next();if(!value.hasStringValue())continue;
    Map<String,Object> row=new LinkedHashMap<>();row.put("address",value.getAddress().toString());row.put("value",String.valueOf(value.getValue()));
    writer.write(gson.toJson(row));writer.newLine();}
  }
  int maximum=Integer.parseInt(args[3]);if(maximum<=0)maximum=Integer.MAX_VALUE;FunctionIterator iterator=program.getFunctionManager().getFunctions(true);
  try(BufferedWriter writer=Files.newBufferedWriter(out.resolve("functions.jsonl"),StandardCharsets.UTF_8)) {
   while(iterator.hasNext() && count<maximum) {monitor.checkCancelled();Function f=iterator.next();count++;
    Map<String,Object> row=new LinkedHashMap<>();row.put("address",f.getEntryPoint().toString());row.put("name",f.getName(true));row.put("bodyBytes",f.getBody().getNumAddresses());
    row.put("thunk",f.isThunk());row.put("status","indexed_only");List<Map<String,Object>> refs=new ArrayList<>();
    InstructionIterator instructions=program.getListing().getInstructions(f.getBody(),true);int examined=0;boolean capped=false;
    while(instructions.hasNext()) {Instruction ins=instructions.next();++examined;
     for(Reference ref:ins.getReferencesFrom()) {if(!ref.getToAddress().isMemoryAddress() && !ref.isExternalReference())continue;
      Map<String,Object> r=new LinkedHashMap<>();r.put("from",ref.getFromAddress().toString());r.put("to",ref.getToAddress().toString());r.put("type",ref.getReferenceType().toString());refs.add(r);
      }
     if(capped)break;
    }
    row.put("references",refs);row.put("referencesCapped",capped);row.put("instructionCount",examined);
    writer.write(gson.toJson(row));writer.newLine();
   }
  }
  Map<String,Object> summary=new LinkedHashMap<>();summary.put("schema","resource-ghidra-function-inventory-v1");summary.put("program",program.getName());summary.put("executableSha256",program.getExecutableSHA256());summary.put("inventoryOnly",true);summary.put("submitted",count);summary.put("decompiled",0);summary.put("failed",0);summary.put("capped",iterator.hasNext());summary.put("selectedMissing",List.of());summary.put("scope","Static function boundaries and analyzed references; no semantic reverse-engineering claim");
  summary.put("imageBase",program.getImageBase().toString());summary.put("languageId",program.getLanguageID().toString());
  Files.writeString(out.resolve("summary.json"),gson.toJson(summary),StandardCharsets.UTF_8);
 }
}
