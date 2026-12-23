sealed record StudioLod(float Distance, StudioBodyGroup[] Bodies);
static partial class StudioCompiler
{
    private sealed record LodSource(float Distance, Dictionary<string,string?> Models, Dictionary<string,string> Bones);

    private static LodSource ParseLod(string file,string[] fields)
    {
        float distance=Number(fields[1]);
        if(distance<0)throw new FormatException("LOD distance must be nonnegative.");
        var models=new Dictionary<string,string?>(StringComparer.OrdinalIgnoreCase);
        var bones=new Dictionary<string,string>(StringComparer.OrdinalIgnoreCase);
        for(int i=2;i<fields.Length;){
            string command=fields[i++].ToLowerInvariant();
            int required=command=="removemodel"?1:2;
            if(i+required>fields.Length)throw new FormatException($"Missing {command} arguments in $lod.");
            string source=fields[i++];
            switch(command){
                case "replacemodel":
                case "removemodel":
                    string? replacement=command=="removemodel"?null:ResolveSmd(file,fields[i++]);
                    if(!models.TryAdd(ResolveSmd(file,source),replacement))
                        throw new FormatException($"Duplicate LOD model: {source}");
                    break;
                case "replacebone":
                    if(!bones.TryAdd(source,fields[i++]))throw new FormatException($"Duplicate LOD bone: {source}");
                    break;
                default:throw new FormatException($"Unsupported $lod operation: {command}");
            }
        }
        return new(distance,models,bones);
    }

    private static StudioLod[] ResolveLods(List<LodSource> levels,List<BodyInput> bodies,
        Dictionary<string,ParsedSmd> files,StudioBone[] bones,Dictionary<string,string> renames,int jobs,int remaining)
    {
        var result=new List<StudioLod>();
        var names=bones.Select((b,i)=>(b.Name,i)).ToDictionary(x=>x.Name,x=>x.i,StringComparer.OrdinalIgnoreCase);
        foreach(var level in levels){
            if(result.Count>0 && level.Distance<=result[^1].Distance)
                throw new FormatException("LOD distances must increase.");
            foreach(var path in level.Models.Keys)
                if(!bodies.Any(b=>b.Options.Any(o=>string.Equals(o.Path,path,StringComparison.OrdinalIgnoreCase))))
                    throw new FormatException($"LOD references an undeclared body: {path}");
            foreach(var (from,to) in level.Bones)
                if(!names.ContainsKey(from)||!names.ContainsKey(to))
                    throw new FormatException($"Unresolved LOD bone: {from} -> {to}");
            var targets=new int[bones.Length];
            for(int i=0;i<bones.Length;i++){
                string name=bones[i].Name;
                int steps=0;
                while(level.Bones.TryGetValue(name,out var next)){
                    if(++steps>bones.Length)throw new FormatException("Cyclic LOD bone replacement.");
                    name=next;
                }
                targets[i]=names[name];
            }
            StudioBodyOption Resolve(BodyOptionInput opt){
                if(opt.Path==null)return new(opt.Name,[]);
                if(!level.Models.TryGetValue(opt.Path,out var path))path=opt.Path;
                if(path==null)return new(opt.Name,[]);
                if(!files.TryGetValue(path,out var mesh))files.Add(path,mesh=ReadSmdSource(path,true,jobs));
                remaining-=mesh.Corners.Length;
                if(remaining<0)throw new FormatException("Combined LOD geometry exceeds the corner budget.");
                var map=BoneRemap(mesh.Bones,bones).Select(i=>targets[i]).ToArray();
                var corners=RemapCorners(mesh.Corners,map,renames);
                if(level.Bones.Count!=0)for(int i=0;i<corners.Length;i++){
                    if(corners[i].Weights is not {Length:>1} weights)continue;
                    var merged=weights.GroupBy(w=>w.Bone).Select(g=>new BoneWeight(g.Key,g.Sum(w=>w.Weight)))
                        .OrderByDescending(w=>w.Weight).ToArray();
                    corners[i]=corners[i] with {Weights=merged};
                }
                return new(opt.Name,corners);
            }
            var groups=bodies.Select(b=>new StudioBodyGroup(b.Name,b.Options.Select(Resolve).ToArray())).ToArray();
            result.Add(new(level.Distance,groups));
        }
        return result.ToArray();
    }
}
