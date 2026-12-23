// Original ReSource adapter to installed Ghidra APIs. Never executes targets.
import ghidra.GhidraLaunchable;
import ghidra.GhidraApplicationLayout;
import ghidra.framework.Application;
import ghidra.framework.HeadlessGhidraApplicationConfiguration;
import ghidra.base.project.GhidraProject;
import ghidra.program.model.listing.Program;
import ghidra.util.task.TaskMonitor;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.app.cmd.function.CreateFunctionCmd;
import ghidra.program.model.symbol.SourceType;
import java.io.File;
import java.nio.file.*;
import com.google.gson.Gson;
import java.util.*;
import ghidra.program.model.data.*;
import ghidra.program.model.listing.*;

public class ResourceNativeLauncher implements GhidraLaunchable {
    private void applyTypes(Program program,Path profile) throws Exception {
        if(!Files.isRegularFile(profile))return;
        Gson gson=new Gson();Map<?,?> document=gson.fromJson(Files.readString(profile),Map.class);
        if(!program.getExecutableSHA256().equals(document.get("binarySha256")))throw new IllegalArgumentException("Type profile binary differs");
        int tx=program.startTransaction("Evidence-backed ReSource types");boolean committed=false;
        try {
            Map<String,DataType> types=new HashMap<>();
            types.put("void",VoidDataType.dataType);types.put("float",FloatDataType.dataType);
            types.put("u32",UnsignedIntegerDataType.dataType);types.put("u64",UnsignedLongLongDataType.dataType);
            types.put("i32",IntegerDataType.dataType);types.put("u8",ByteDataType.dataType);
            types.put("float_ptr",new PointerDataType(FloatDataType.dataType,program.getDefaultPointerSize(),program.getDataTypeManager()));
            types.put("cstring",new PointerDataType(CharDataType.dataType,program.getDefaultPointerSize(),program.getDataTypeManager()));
            types.put("pointer",new PointerDataType(VoidDataType.dataType,program.getDefaultPointerSize(),program.getDataTypeManager()));
            types.put("double",DoubleDataType.dataType);types.put("i64",LongLongDataType.dataType);
            types.put("u16",UnsignedShortDataType.dataType);types.put("i16",ShortDataType.dataType);
            Map<String,Structure> structures=new LinkedHashMap<>();
            List<?> declarations=document.get("types") instanceof List ? (List<?>)document.get("types") : List.of();
            for(Object raw:declarations){
                Map<?,?> row=(Map<?,?>)raw;String id=(String)row.get("id");
                if("pointer".equals(row.get("kind"))||"array".equals(row.get("kind")))continue;
                int size=((Number)row.get("size")).intValue();
                if(id==null||size<1||size>16777216)throw new IllegalArgumentException("Invalid type declaration");
                StructureDataType shape=new StructureDataType(new CategoryPath("/ReSourceEvidence"),(String)row.get("name"),size);
                Structure installed=(Structure)program.getDataTypeManager().addDataType(shape,DataTypeConflictHandler.REPLACE_HANDLER);
                structures.put(id,installed);types.put(id,"structure_pointer".equals(row.get("kind"))?new PointerDataType(installed,program.getDefaultPointerSize(),program.getDataTypeManager()):installed);
            }
            Set<String> pending=new LinkedHashSet<>();
            for(Object raw:declarations){Map<?,?> row=(Map<?,?>)raw;if(!structures.containsKey((String)row.get("id")))pending.add((String)row.get("id"));}
            while(!pending.isEmpty()){
                boolean advanced=false;
                for(Object raw:declarations){
                    Map<?,?> row=(Map<?,?>)raw;String id=(String)row.get("id");if(!pending.contains(id))continue;
                    DataType element=types.get((String)row.get("target"));if(element==null)continue;
                    if("pointer".equals(row.get("kind")))types.put(id,new PointerDataType(element,program.getDefaultPointerSize(),program.getDataTypeManager()));
                    else if("array".equals(row.get("kind"))){
                        int count=((Number)row.get("count")).intValue();
                        if(count<1||element.getLength()<1||(long)count*element.getLength()>16777216)throw new IllegalArgumentException("Invalid array extent");
                        types.put(id,new ArrayDataType(element,count,element.getLength(),program.getDataTypeManager()));
                    }else throw new IllegalArgumentException("Unknown type declaration kind");
                    pending.remove(id);advanced=true;
                }
                if(!advanced)throw new IllegalArgumentException("Unresolved or cyclic type aliases: "+pending);
            }
            for(Object raw:declarations){
                Map<?,?> row=(Map<?,?>)raw;String id=(String)row.get("id");Structure shape=structures.get(id);
                if(shape==null)continue;
                for(Object fieldRaw:(List<?>)row.get("fields")){
                    Map<?,?> field=(Map<?,?>)fieldRaw;DataType type=types.get((String)field.get("type"));
                    if(type==null)throw new IllegalArgumentException("Unknown field type");
                    int offset=((Number)field.get("offset")).intValue();
                    if(offset<0||offset+type.getLength()>shape.getLength())throw new IllegalArgumentException("Field outside type");
                    shape.replaceAtOffset(offset,type,type.getLength(),(String)field.get("name"),(String)field.get("evidence"));
                }
                DataType installed=program.getDataTypeManager().addDataType(shape,DataTypeConflictHandler.REPLACE_HANDLER);
                types.put(id,"structure_pointer".equals(row.get("kind"))?new PointerDataType(installed,program.getDefaultPointerSize(),program.getDataTypeManager()):installed);
            }
            List<?> globals=document.get("globals") instanceof List ? (List<?>)document.get("globals") : List.of();
            for(Object raw:globals){
                Map<?,?> row=(Map<?,?>)raw;if(!Boolean.TRUE.equals(row.get("assemblyConfirmed")))continue;
                var address=program.getAddressFactory().getAddress((String)row.get("va"));DataType type=types.get((String)row.get("type"));
                var block=address==null?null:program.getMemory().getBlock(address);
                if(type==null||type.getLength()<1||block==null||block.isExecute()||!block.contains(address.add(type.getLength()-1)))throw new IllegalArgumentException("Typed global outside data block");
                var existing=program.getListing().getDataAt(address);
                if(existing==null||!existing.getDataType().isEquivalent(type)){
                    program.getListing().clearCodeUnits(address,address.add(type.getLength()-1),false);
                    program.getListing().createData(address,type);
                }
            }
            for(Object raw:(List<?>)document.get("functions")) {
                Map<?,?> row=(Map<?,?>)raw;
                if(!Boolean.TRUE.equals(row.get("assemblyConfirmed")))continue;
                var address=program.getAddressFactory().getAddress((String)row.get("va"));
                Function f=program.getFunctionManager().getFunctionAt(address);
                if(f==null)throw new IllegalArgumentException("Profile function missing: "+address);
                List<?> params=(List<?>)row.get("parameters");Parameter[] typed=new Parameter[params.size()];
                for(int k=0;k<params.size();k++){Map<?,?> p=(Map<?,?>)params.get(k);DataType type=types.get((String)p.get("type"));if(type==null)throw new IllegalArgumentException("Unknown parameter type: "+p.get("type"));typed[k]=new ParameterImpl((String)p.get("name"),type,program);}
                f.updateFunction(null,new ReturnParameterImpl(types.get((String)row.get("returns")),program),
                    Function.FunctionUpdateType.DYNAMIC_STORAGE_ALL_PARAMS,true,SourceType.USER_DEFINED,typed);
                f.setComment("Evidence profile: "+row.get("evidence")+"; partial recovered contract, not original source.");
            }
            committed=true;
        }finally{program.endTransaction(tx,committed);}
    }
    public void launch(GhidraApplicationLayout layout,String[] args) throws Exception {
        if(args.length!=7)throw new IllegalArgumentException("input output threads timeout maximum");
        Application.initializeApplication(layout,new HeadlessGhidraApplicationConfiguration());
        Path out=Paths.get(args[1]).toAbsolutePath();
        Path database=args[5].equals("-")?out.resolve("database"):Paths.get(args[5]);
        boolean resume=Files.exists(database.resolve("ReSourceAnalysis.gpr"));
        GhidraProject project=resume?GhidraProject.openProject(database.toString(),"ReSourceAnalysis",true):GhidraProject.createProject(database.toString(),"ReSourceAnalysis",false);
        try {
            boolean needsAnalysis=project.getRootFolder().getFile(new File(args[0]).getName())==null;
            Program program=needsAnalysis?project.importProgram(new File(args[0])):project.openProgram("/",new File(args[0]).getName(),false);
            if(program==null)throw new IllegalArgumentException("No matching program loader");
            if(needsAnalysis) {
                // Explicit address batches need only their own control-flow graphs.
                // Reference-based selection still needs the full cross-reference index.
                boolean scoped=!args[6].isEmpty()&&!args[6].equals("-")&&!args[6].equals("inventory")&&!args[6].contains("ref:");
                if(scoped) {
                    int transaction=program.startTransaction("ReSource explicit function batch");
                    boolean committed=false;
                    try {
                        for(String spec:args[6].split(",")) {
                            String raw=spec.startsWith("at:")?spec.substring(3):spec;
                            var address=program.getAddressFactory().getAddress(raw);
                            if(address==null||!program.getMemory().contains(address))throw new IllegalArgumentException("Selected function outside program: "+raw);
                            if(!new DisassembleCommand(address,null,true).applyTo(program,TaskMonitor.DUMMY))throw new IllegalStateException("Cannot disassemble selected function: "+raw);
                            if(program.getFunctionManager().getFunctionContaining(address)==null && !new CreateFunctionCmd(null,address,null,SourceType.ANALYSIS).applyTo(program,TaskMonitor.DUMMY))throw new IllegalStateException("Cannot define selected function: "+raw);
                        }
                        committed=true;
                    } finally {program.endTransaction(transaction,committed);}
                } else project.analyze(program);
            }
            if(needsAnalysis)project.saveAs(program,"/",new File(args[0]).getName(),true);
            String queueEnv=System.getenv("RESOURCE_NATIVE_SESSION_QUEUE");
            ResourceBatchExport exporter=new ResourceBatchExport();
            exporter.keepWarm(queueEnv!=null);
            try {
                String profile=System.getenv("RESOURCE_NATIVE_TYPE_PROFILE");
                if(profile!=null)applyTypes(program,Paths.get(profile));
                if(args[6].equals("session")){
                    Path export=out.resolve("export");Files.createDirectories(export);
                    Map<String,Object> summary=new LinkedHashMap<>();summary.put("schema","resource-ghidra-session-v1");
                    summary.put("program",program.getName());summary.put("executableSha256",program.getExecutableSHA256());
                    summary.put("imageBase",program.getImageBase().toString());summary.put("submitted",0);summary.put("decompiled",0);
                    summary.put("failed",0);summary.put("capped",false);summary.put("selectedMissing",List.of());
                    Files.writeString(export.resolve("summary.json"),new Gson().toJson(summary));
                }else exporter.export(program,TaskMonitor.DUMMY,new String[]{out.resolve("export").toString(),args[2],args[3],args[4],args[6]});
                if(queueEnv!=null){
                    Path queue=Paths.get(queueEnv).toAbsolutePath();Files.createDirectories(queue);
                    Files.writeString(queue.resolve("READY"),program.getExecutableSHA256());
                    long idle=System.currentTimeMillis();Gson gson=new Gson();
                    while(!Files.exists(queue.resolve("STOP"))&&System.currentTimeMillis()-idle<300000){
                        List<Path> jobs;
                        try(var listing=Files.list(queue)){jobs=listing.filter(p->p.getFileName().toString().endsWith(".job.json")).sorted().toList();}
                        if(jobs.isEmpty()){Thread.sleep(200);continue;}
                        for(Path job:jobs){
                            Map<?,?> request=gson.fromJson(Files.readString(job),Map.class);
                            Path destination=Paths.get((String)request.get("out")).toAbsolutePath().normalize();
                            Path analysisRoot=queue.getParent();
                            if(!destination.startsWith(analysisRoot)||destination.equals(analysisRoot))throw new IllegalArgumentException("Session output outside analysis root");
                            List<?> functions=(List<?>)request.get("functions");
                            if(functions.isEmpty()||functions.stream().anyMatch(x->!x.toString().matches("(?:(?:at|ref):)?[0-9a-fA-F]{1,16}")))throw new IllegalArgumentException("Invalid session selection");
                            Files.createDirectories(destination);
                            try{
                                String timeout=request.get("timeoutSeconds") instanceof Number ? Integer.toString(((Number)request.get("timeoutSeconds")).intValue()):args[3];
                                exporter.export(program,TaskMonitor.DUMMY,new String[]{destination.resolve("export").toString(),args[2],timeout,Integer.toString(functions.size()),String.join(",",functions.stream().map(Object::toString).toList())});
                                Files.writeString(job.resolveSibling(job.getFileName()+".done"),"complete");
                            }catch(Exception failure){Files.writeString(job.resolveSibling(job.getFileName()+".error"),failure.toString());}
                            Files.move(job,job.resolveSibling(job.getFileName()+".processed"),StandardCopyOption.REPLACE_EXISTING);idle=System.currentTimeMillis();
                        }
                    }
                    Files.deleteIfExists(queue.resolve("READY"));
                }
            }finally{exporter.close();}
        } finally {project.close();}
    }
}
