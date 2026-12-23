// Original ReSource read-only analysis exporter. Target strings/code are data.
// @category ReSource
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.data.*;
import ghidra.util.task.TaskMonitor;
import com.google.gson.Gson;
import java.nio.file.*;
import java.nio.charset.StandardCharsets;
import java.io.*;
import java.util.*;
import java.util.concurrent.*;
import java.security.MessageDigest;
import ghidra.app.cmd.function.CreateFunctionCmd;

public class ResourceBatchExport {
    private final Gson gson=new Gson();
    private final List<DecompInterface> interfaces=Collections.synchronizedList(new ArrayList<>());
    private ExecutorService residentPool;
    private ThreadLocal<DecompInterface> residentLocal;
    private boolean keepWarm=false;
    public void keepWarm(boolean value){keepWarm=value;}
    public void close() throws Exception {
        if(residentPool!=null){residentPool.shutdownNow();residentPool.awaitTermination(30,TimeUnit.SECONDS);}
        for(DecompInterface d:interfaces)d.dispose();interfaces.clear();residentPool=null;residentLocal=null;
    }
    public void flushTypes(){for(DecompInterface d:interfaces)d.flushCache();}
    private String sha(String text) throws Exception {return HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256").digest(text.getBytes(StandardCharsets.UTF_8)));}
    public void export(Program currentProgram, TaskMonitor monitor, String[] args) throws Exception {
        if(args.length!=5)throw new IllegalArgumentException("output threads timeoutSeconds maxFunctions");
        if(args[4].equals("inventory")){new ResourceFunctionInventory().export(currentProgram,monitor,args);return;}
        Path out=Paths.get(args[0]).toAbsolutePath();Files.createDirectories(out);
        int threads=Integer.parseInt(args[1]), timeout=Integer.parseInt(args[2]), maximum=Integer.parseInt(args[3]);
        if(threads<1||threads>Math.max(1,Runtime.getRuntime().availableProcessors())*2||timeout<1||maximum<0)throw new IllegalArgumentException("Invalid thread, timeout or function budget");
        if(maximum==0)maximum=Integer.MAX_VALUE; // 0 selects every function in the program
        if(residentLocal==null)residentLocal=ThreadLocal.withInitial(()->{
            DecompInterface d=new DecompInterface();d.toggleCCode(true);d.toggleSyntaxTree(false);
            DecompileOptions options=new DecompileOptions();
            String cap=System.getenv("RESOURCE_NATIVE_MAX_INSTRUCTIONS");
            int instructions=cap==null?1000000:Integer.parseInt(cap);
            if(instructions<1)throw new IllegalArgumentException("Invalid decompiler instruction budget");
            options.setMaxInstructions(instructions);d.setOptions(options);
            if(!d.openProgram(currentProgram))throw new IllegalStateException("Decompiler rejected program");
            interfaces.add(d);return d;
        });
        ThreadLocal<DecompInterface> local=residentLocal;
        if(residentPool==null)residentPool=Executors.newFixedThreadPool(threads);
        ExecutorService pool=residentPool;
        CompletionService<Map<String,Object>> done=new ExecutorCompletionService<>(pool);
        Set<String> selected=new LinkedHashSet<>();Map<String,String> addressSelections=new LinkedHashMap<>();Map<String,Integer> referenceSelections=new LinkedHashMap<>();
        Map<String,List<Map<String,Object>>> referenceDetails=new LinkedHashMap<>();
        if(!args[4].isEmpty()&&!args[4].equals("-"))for(String spec:args[4].split(",")){
            if(spec.startsWith("at:")){
                String raw=spec.substring(3);if(!raw.matches("[0-9a-fA-F]{1,16}"))throw new IllegalArgumentException("Invalid containing-function address");
                var address=currentProgram.getAddressFactory().getAddress(raw);
                var owner=address==null?null:currentProgram.getFunctionManager().getFunctionContaining(address);
                String key=owner==null?raw:owner.getEntryPoint().toString();
                addressSelections.put(raw,owner==null?"unresolved":key);selected.add(key);
            }else if(spec.startsWith("ref:")){
                String raw=spec.substring(4);if(!raw.matches("[0-9a-fA-F]{1,16}"))throw new IllegalArgumentException("Invalid reference selection");
                var address=currentProgram.getAddressFactory().getAddress(raw);if(address==null)throw new IllegalArgumentException("Unknown reference address space");
                var references=currentProgram.getReferenceManager().getReferencesTo(address);int count=0;List<Map<String,Object>> details=new ArrayList<>();
                while(references.hasNext()){
                    monitor.checkCancelled();++count;
                    var reference=references.next();var owner=currentProgram.getFunctionManager().getFunctionContaining(reference.getFromAddress());
                    if(owner!=null)selected.add(owner.getEntryPoint().toString());
                    if(details.size()<256){Map<String,Object> detail=new LinkedHashMap<>();detail.put("from",reference.getFromAddress().toString());detail.put("type",reference.getReferenceType().toString());detail.put("owner",owner==null?null:owner.getEntryPoint().toString());details.add(detail);}
                }
                referenceSelections.put(raw,count);
                referenceDetails.put(raw,details);
            }else{
                if(!spec.matches("[0-9a-fA-F]{1,16}"))throw new IllegalArgumentException("Invalid function address");
                var address=currentProgram.getAddressFactory().getAddress(spec);
                var block=address==null?null:currentProgram.getMemory().getBlock(address);
                // Explicit entry requests may name small callback labels absent
                // from the original function index. Never define data as code.
                if(block!=null&&block.isExecute()&&currentProgram.getFunctionManager().getFunctionContaining(address)==null
                    &&currentProgram.getListing().getInstructionAt(address)!=null){
                    int tx=currentProgram.startTransaction("Define selected callback entry");boolean committed=false;
                    try{committed=new CreateFunctionCmd(null,address,null,SourceType.USER_DEFINED).applyTo(currentProgram,monitor);}
                    finally{currentProgram.endTransaction(tx,committed);}
                    if(committed)flushTypes();
                }
                selected.add(address==null?spec:address.toString());
            }
        }
        Iterator<Function> iterator;
        if(selected.isEmpty())iterator=currentProgram.getFunctionManager().getFunctions(true);
        else iterator=selected.stream().map(a->currentProgram.getFunctionManager().getFunctionAt(currentProgram.getAddressFactory().getAddress(a))).filter(Objects::nonNull).iterator();
        if(!referenceSelections.isEmpty())Files.writeString(out.resolve("reference-selections.json"),gson.toJson(referenceDetails),StandardCharsets.UTF_8);
        if(!referenceSelections.isEmpty()&&selected.isEmpty())throw new IllegalArgumentException("No owning functions for selected references; bounded raw references retained");
        Set<String> foundSelected=new HashSet<>();
        int pending=0,submitted=0,passed=0,failed=0;
        Path cache=out.resolve("completed");Files.createDirectories(cache);
        try(BufferedWriter writer=Files.newBufferedWriter(out.resolve("functions.jsonl"),StandardCharsets.UTF_8,StandardOpenOption.CREATE,StandardOpenOption.TRUNCATE_EXISTING)){
            while((iterator.hasNext()&&submitted<maximum)||pending>0){
                monitor.checkCancelled();
                while(iterator.hasNext()&&submitted<maximum&&pending<threads*2){
                    Function f=iterator.next();if(!selected.isEmpty()&&!selected.contains(f.getEntryPoint().toString()))continue;foundSelected.add(f.getEntryPoint().toString());submitted++;
                    Path checkpoint=cache.resolve(f.getEntryPoint().toString()+".json");
                    if(Files.isRegularFile(checkpoint)) {
                       try {
                        Map envelope=gson.fromJson(Files.readString(checkpoint),Map.class);String text=(String)envelope.get("payload");
                        if(text==null||!sha(text).equals(envelope.get("sha256")))throw new IOException("Checkpoint digest mismatch");Map previous=gson.fromJson(text,Map.class);
                        if("decompiled".equals(previous.get("status"))&&f.getEntryPoint().toString().equals(previous.get("address"))) {
                            writer.write(text);writer.newLine();passed++;continue;
                        }
                       }catch(IOException|RuntimeException invalid){Files.deleteIfExists(checkpoint);}
                    }
                    pending++;
                    done.submit(()->{
                        Map<String,Object> row=new LinkedHashMap<>();
                        row.put("address",f.getEntryPoint().toString());row.put("name",f.getName(true));
                        row.put("signature",f.getSignature().toString());row.put("bodyBytes",f.getBody().getNumAddresses());
                        List<Map<String,Object>> refs=new ArrayList<>();
                        InstructionIterator instructions=currentProgram.getListing().getInstructions(f.getBody(),true);
                        int examined=0;boolean capped=false;
                        while(instructions.hasNext()){
                            Instruction ins=instructions.next();
                            ++examined;
                            for(Reference ref:ins.getReferencesFrom()){
                                Map<String,Object> r=new LinkedHashMap<>();r.put("from",ref.getFromAddress().toString());
                                r.put("to",ref.getToAddress().toString());r.put("type",ref.getReferenceType().toString());refs.add(r);
                            }
                            if(capped)break;
                        }
                        row.put("references",refs);row.put("referencesCapped",capped);
                        List<String> unresolved=new ArrayList<>();
                        InstructionIterator sites=currentProgram.getListing().getInstructions(f.getBody(),true);
                        while(sites.hasNext()) { Instruction site=sites.next();if(site.getFlowType().isCall()&&site.getFlows().length==0)unresolved.add(site.getAddress().toString()); }
                        row.put("unresolvedIndirectCalls",unresolved);
                        try{
                            DecompileResults result=local.get().decompileFunction(f,timeout,TaskMonitor.DUMMY);
                            boolean ok=result.decompileCompleted()&&result.getDecompiledFunction()!=null;
                            row.put("status",ok?"decompiled":"failed");
                            if(ok){row.put("pseudocode",result.getDecompiledFunction().getC());row.put("warnings",result.getErrorMessage());}
                            else {row.put("error",result.getErrorMessage());DecompInterface broken=local.get();broken.dispose();interfaces.remove(broken);local.remove();}
                        }catch(Exception e){row.put("status","failed");row.put("error",e.toString());}
                        return row;
                    });
                }
                if(pending>0){
                    Future<Map<String,Object>> future=done.poll(1,TimeUnit.SECONDS);
                    if(future==null)continue;
                    Map<String,Object> row=future.get();pending--;
                    if("decompiled".equals(row.get("status")))passed++;else failed++;
                    String encoded=gson.toJson(row);
                    if("decompiled".equals(row.get("status"))) {
                        Path saved=cache.resolve(row.get("address")+".json"),temp=cache.resolve(row.get("address")+".tmp");
                        Map<String,String> envelope=new LinkedHashMap<>();envelope.put("payload",encoded);envelope.put("sha256",sha(encoded));Files.writeString(temp,gson.toJson(envelope));Files.move(temp,saved,StandardCopyOption.REPLACE_EXISTING);
                    }
                    writer.write(encoded);writer.newLine();writer.flush();
                }
            }
        }finally{
            if(!keepWarm)close();
        }
        List<Map<String,Object>> types=new ArrayList<>();
        Iterator<DataType> typeIterator=currentProgram.getDataTypeManager().getAllDataTypes();
        while(typeIterator.hasNext()&&types.size()<50000) {
            DataType type=typeIterator.next();if(!(type instanceof Structure))continue;
            Structure structure=(Structure)type;Map<String,Object> item=new LinkedHashMap<>();
            item.put("name",type.getPathName());item.put("bytes",type.getLength());
            List<Map<String,Object>> fields=new ArrayList<>();
            for(DataTypeComponent component:structure.getDefinedComponents()) {
                Map<String,Object> field=new LinkedHashMap<>();field.put("offset",component.getOffset());field.put("bytes",component.getLength());field.put("name",component.getFieldName());field.put("type",component.getDataType().getPathName());fields.add(field);
            }
            item.put("fields",fields);item.put("authority","Ghidra analysis/type archives; not independently verified source declarations");types.add(item);
        }
        Files.writeString(out.resolve("types.json"),gson.toJson(types));
        Map<String,Object> summary=new LinkedHashMap<>();
        summary.put("schema","resource-ghidra-export-v1");summary.put("program",currentProgram.getName());
        summary.put("imageBase",currentProgram.getImageBase().toString());summary.put("languageId",currentProgram.getLanguageID().toString());
        summary.put("executableSha256",currentProgram.getExecutableSHA256());summary.put("submitted",submitted);
        summary.put("decompiled",passed);summary.put("failed",failed);summary.put("capped",iterator.hasNext());
        Set<String> missing=new HashSet<>(selected);missing.removeAll(foundSelected);summary.put("selectedMissing",missing);
        summary.put("containingFunctionSelections",addressSelections);summary.put("referenceSelections",referenceSelections);
        summary.put("referenceSelectionDetails",referenceDetails);
        summary.put("scope","Ghidra pseudocode and analyzed references; not original or verified recompilable source");
        Files.writeString(out.resolve("summary.json"),gson.toJson(summary),StandardOpenOption.CREATE,StandardOpenOption.TRUNCATE_EXISTING);
    }
}
