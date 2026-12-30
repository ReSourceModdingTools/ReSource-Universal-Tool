using System.Globalization;
using System.Text;

sealed record QcBounds(Vector3 Min, Vector3 Max);
sealed record QcHitbox(string Bone, int Group, QcBounds Bounds, string Name, bool Critical,
    string HitGroup);
sealed record QcHitboxSet(string Name, List<QcHitbox> Boxes);
sealed class QcModelMetadata
{
    internal Vector3? Eye, Illumination;
    internal string? IlluminationBone, KeyValues;
    internal QcBounds? Hull, View;
    internal string Surface = "default";
    internal int Contents = 1, Flags, IlluminationAttachment;
    internal readonly Dictionary<string,string> Surfaces = new(StringComparer.OrdinalIgnoreCase);
    internal readonly Dictionary<string,int> Masks = new(StringComparer.OrdinalIgnoreCase);
    internal readonly HashSet<string> Merge = new(StringComparer.OrdinalIgnoreCase);
    internal readonly HashSet<string> HitBones = new(StringComparer.OrdinalIgnoreCase);
    internal readonly Dictionary<string,string> Single = new(StringComparer.OrdinalIgnoreCase);
    internal readonly List<string> Includes = new();
    internal readonly List<string> Followers = new();
    internal readonly List<QcHitboxSet> Sets = new();
}

static partial class StudioCompiler
{
    private static Vector3 QcPoint(string[] f, int i) => new(Number(f[i]),Number(f[i+1]),Number(f[i+2]));

    private static QcBounds QcBox(string[] f, int i)
    {
        var min=QcPoint(f,i); var max=QcPoint(f,i+3);
        return new(Vector3.Min(min,max),Vector3.Max(min,max));
    }

    private static int QcContents(IEnumerable<string> tokens)
    {
        int mask=0; bool any=false, empty=false;
        foreach (var token in tokens.SelectMany(t=>t.Split(' ',StringSplitOptions.RemoveEmptyEntries)))
        {
            any=true;
            switch(token.ToLowerInvariant())
            {
                case "notsolid": empty=true; break;
                case "solid": mask|=1; break;
                case "window": mask|=2; break;
                case "grate": mask|=8; break;
                case "water": mask|=32; break;
                case "playerclip": mask|=0x10000; break;
                case "titanclip": mask|=0x200000; break;
                case "bulletclip": mask|=0x400000; break;
                case "monster": mask|=0x2000000; break;
                case "debris": mask|=0x4000000; break;
                default: throw new FormatException($"Unknown contents value '{token}'.");
            }
        }
        if (!any || (empty && mask!=0)) throw new FormatException("Invalid or conflicting contents values.");
        return mask;
    }

    private static string QcText(string text)
    {
        if (string.IsNullOrWhiteSpace(text) || text.Any(char.IsControl))
            throw new FormatException("A name is empty or has control characters.");
        return text;
    }

    private static void ParseHitbox(QcModelMetadata meta,string[] f)
    {
        if (meta.Sets.Count==0) meta.Sets.Add(new("default",new()));
        var set=meta.Sets[^1];
        if (!int.TryParse(f[1],NumberStyles.Integer,CultureInfo.InvariantCulture,out int group))
            throw new FormatException("Invalid hitbox group.");
        string name="",hitGroup=""; bool critical=false;
        for(int i=9;i<f.Length;i++)
        {
            if(f[i].Equals("force_crit",StringComparison.OrdinalIgnoreCase)) critical=true;
            else if(f[i].Equals("hitdata_group",StringComparison.OrdinalIgnoreCase) && i+1<f.Length)
                hitGroup=f[++i];
            else if(i==9) name=f[i];
            else throw new FormatException($"Unknown hitbox option '{f[i]}'.");
        }
        meta.HitBones.Add(f[2]);
        set.Boxes.Add(new(f[2],group,QcBox(f,3),name,critical,hitGroup));
    }

    private static bool ReadModelDirective(QcModelMetadata meta, string[] f)
    {
        string key=f[0].ToLowerInvariant();
        switch(key)
        {
            case "$eyeposition" when f.Length==4: meta.Eye=QcPoint(f,1); break;
            case "$illumposition" when f.Length is 4 or 5:
                var p=QcPoint(f,1);
                if(f.Length==5){meta.IlluminationBone=QcText(f[4]);meta.Illumination=p;}
                else meta.Illumination=new(p.Y,-p.X,p.Z);
                break;
            case "$bbox" when f.Length==7: meta.Hull=QcBox(f,1); break;
            case "$cbox" when f.Length==7: meta.View=QcBox(f,1); break;
            case "$surfaceprop" when f.Length==2: meta.Surface=Surface(f[1]); break;
            case "$contents" when f.Length>=2: meta.Contents=QcContents(f.Skip(1)); break;
            case "$jointsurfaceprop" when f.Length==3:
                meta.Surfaces[f[1]]=Surface(f[2]);
                return true;
            case "$jointcontents" when f.Length>=3:
                meta.Masks[f[1]]=QcContents(f.Skip(2));
                return true;
            case "$bonemerge" when f.Length==2: meta.Merge.Add(QcText(f[1])); return true;
            case "$includemodel" when f.Length==2:
                string path=QcText(f[1]).Replace('\\','/');
                if(path.Contains(':')||path.Split('/').Any(s=>s is "" or "." or ".."))
                    throw new FormatException("Expected a relative model include path.");
                meta.Includes.Add(path); return true;
            case "$casttextureshadows" when f.Length==1: meta.Flags|=0x40000; break;
            case "$sectionframes" when f.Length==3
                && int.TryParse(f[1],NumberStyles.Integer,CultureInfo.InvariantCulture,out int frames) && frames>0
                && int.TryParse(f[2],NumberStyles.Integer,CultureInfo.InvariantCulture,out int threshold)
                && threshold>=0:
                Console.Error.WriteLine(
                    "Warning: $sectionframes is a source packing hint. ReMDL uses the target animation section size.");
                break;
            case "$opaque" when f.Length==1: meta.Flags|=4; break;
            case "$mostlyopaque" when f.Length==1: meta.Flags|=8; break;
            case "$noforcedfade" when f.Length==1: meta.Flags|=0x800; break;
            case "$forcephonemecrossfade" when f.Length==1: meta.Flags|=0x1000; break;
            case "$ambientboost" when f.Length==1: meta.Flags|=0x10000; break;
            case "$donotcastshadows" when f.Length==1: meta.Flags|=0x20000; break;
            case "$hboxset" when f.Length==2:
                meta.Sets.Add(new(QcText(f[1]),new())); return true;
            case "$hbox" when f.Length>=9: ParseHitbox(meta,f); return true;
            case "$skipboneinbbox" when f.Length==1:
                // Hitboxes are already serialized with their authored extents, without expanding to the bone origin.
                break;
            case "$bonefollowers" when f.Length>=2:
                foreach(var name in f.Skip(1))
                {
                    if(!meta.Followers.Contains(name,StringComparer.OrdinalIgnoreCase))
                        meta.Followers.Add(QcText(name));
                }
                break;
            case "$keyvalues":
                if(f.Length==3 && f[1]=="" && f[2]=="") break;
                var text=new StringBuilder("mdlkeyvalue\n{\n");
                foreach(var field in f.Skip(1))
                {
                    if(field==OpenBrace) text.Append("{\n");
                    else if(field==CloseBrace) text.Append("}\n");
                    else text.Append('"').Append(field).Append("\" ");
                }
                meta.KeyValues=text.Append("\n}\n").ToString();
                break;
            case "$maxverts" when f.Length==2
                && int.TryParse(f[1],NumberStyles.Integer,CultureInfo.InvariantCulture,out int limit) && limit>0:
                Console.Error.WriteLine(
                    "Warning: $maxverts is a source compiler hint. ReMDL uses the target format's mesh limits.");
                break;
            default:return false;
        }
        string stated=string.Join(' ',f.Skip(1));
        if(meta.Single.TryGetValue(key,out string? earlier) && earlier!=stated)
            Note($"{key} is stated more than once. The last one is used.");
        meta.Single[key]=stated;
        return true;

        static string Surface(string name)
        {
            if(name.Trim().Length!=0)return QcText(name);
            Note("an empty surface property means default.");
            return "default";
        }
    }

    private static void ResolveMetadata(QcModelMetadata meta, StudioBone[] bones, List<NativeAttachment> attachments)
    {
        var known=bones.Select(b=>b.Name).ToHashSet(StringComparer.OrdinalIgnoreCase);
        foreach(var bone in meta.Surfaces.Keys.Concat(meta.Masks.Keys).Concat(meta.Merge).Concat(meta.HitBones)
            .Distinct(StringComparer.OrdinalIgnoreCase).Where(bone=>!known.Contains(bone)).ToArray())
        {
            Note($"the QC gives surfaces, contents or hitboxes to bone {bone}, which the model does not have.");
            meta.Surfaces.Remove(bone);meta.Masks.Remove(bone);meta.Merge.Remove(bone);meta.HitBones.Remove(bone);
            foreach(var set in meta.Sets)set.Boxes.RemoveAll(box=>box.Bone.Equals(bone,StringComparison.OrdinalIgnoreCase));
        }
        if(meta.IlluminationBone is string parent && meta.Illumination is Vector3 p)
        {
            if(!known.Contains(parent))throw new FormatException($"Unknown illumination bone '{parent}'.");
            string name="illumposition";
            for(int i=1;attachments.Any(a=>a.Name.Equals(name,StringComparison.OrdinalIgnoreCase));++i)
                name="illumposition_"+i;
            attachments.Add(new(name,parent,[1,0,0,p.X, 0,1,0,p.Y, 0,0,1,p.Z]));
            meta.IlluminationAttachment=attachments.Count;
        }
    }

    // What the engine uses each bone for. The server only calculates bones with a hitbox (0x100), an attachment
    // (0x200) or a follower (0x80000), and a bone needs its parents, so these reach up to the root.
    private static int[] BoneUsage(StudioAsset asset)
    {
        var bones=asset.Bones;
        var usage=new int[bones.Length];
        var index=new Dictionary<string,int>(StringComparer.OrdinalIgnoreCase);
        for(int i=0;i<bones.Length;++i)index.TryAdd(bones[i].Name,i);
        void Mark(IEnumerable<string> names,int flag)
        {
            foreach(var name in names)
                for(int bone=index.GetValueOrDefault(name,-1);bone>=0 && (usage[bone]&flag)==0;bone=bones[bone].Parent)
                    usage[bone]|=flag;
        }
        Mark((asset.Attachments ?? []).Select(a=>a.Bone),0x200);
        if(asset.Metadata is {} meta)
        {
            Mark(meta.HitBones,0x100);
            Mark(meta.Followers,0x80000);
            foreach(var name in meta.Merge)if(index.TryGetValue(name,out int bone))usage[bone]|=0x40000;
        }
        return usage;
    }

    // Bone followers carry the collision of a prop_dynamic along with its animation. The engine takes the bones
    // from a list in the model header and needs a solid with the name of each bone.
    private static void ResolveBoneFollowers(QcModelMetadata meta, StudioBone[] bones, StudioCollision? collision)
    {
        var solids=(collision?.Ragdoll?.Solids ?? []).Select(s=>bones[s.Bone].Name).ToHashSet(StringComparer.OrdinalIgnoreCase);
        foreach(var name in meta.Followers)
            if(!solids.Contains(name))throw new FormatException($"$bonefollowers: '{name}' has no $collisionjoints solid.");
    }

    // IDST53 and IDST54 share the position and hitbox header. After the texture tables
    // IDST53 uses one fewer 32-bit field. Keep all references relative to their owning record.
    private static void WriteModelMetadata(StudioAsset asset, int version, Func<int,int> reserve,
        Action<int,int> integer, Action<int,Vector3> vector, Func<string,int> text)
    {
        if(asset.Metadata is not {} m)return;
        int offset=version==53?-4:0;
        if(m.Eye is {} eye)vector(84,eye);
        if(m.IlluminationAttachment!=0)integer(400+offset,m.IlluminationAttachment);
        else if(m.Illumination is {} illum)vector(96,illum);
        if(m.Hull is {} hull){vector(108,hull.Min);vector(120,hull.Max);}
        if(m.View is {} view){vector(132,view.Min);vector(144,view.Max);}
        integer(340+offset,m.Contents);
        if(m.KeyValues is {} kv){
            integer(320+offset,text(kv));
            integer(324+offset,Encoding.UTF8.GetByteCount(kv)+1);
        }
        if(m.Includes.Count!=0){
            int table=reserve(checked(m.Includes.Count*8));
            integer(344+offset,m.Includes.Count);integer(348+offset,table);
            for(int i=0;i<m.Includes.Count;++i){
                int row=table+8*i;
                integer(row+4,text(m.Includes[i])-row);
            }
        }
        var bones=asset.Bones.Select((b,i)=>(b.Name,i)).ToDictionary(x=>x.Name,x=>x.i,StringComparer.OrdinalIgnoreCase);
        if(m.Followers.Count!=0){
            int list=reserve(checked(m.Followers.Count*4)),field=version==53?468:488;
            integer(field,m.Followers.Count);integer(field+4,list);
            for(int i=0;i<m.Followers.Count;++i)integer(list+4*i,bones[m.Followers[i]]);
        }
        if(m.Sets.Count==0)return;
        int sets=reserve(checked(m.Sets.Count*12)),stride=version==54?44:68;
        integer(176,m.Sets.Count);integer(180,sets);
        for(int i=0;i<m.Sets.Count;++i){
            var set=m.Sets[i]; int start=sets+12*i,boxes=reserve(checked(stride*set.Boxes.Count));
            integer(start,text(set.Name)-start);integer(start+4,set.Boxes.Count);integer(start+8,boxes-start);
            for(int j=0;j<set.Boxes.Count;++j){
                var box=set.Boxes[j];int row=boxes+j*stride;
                integer(row,bones[box.Bone]);integer(row+4,box.Group);
                vector(row+8,box.Bounds.Min);vector(row+20,box.Bounds.Max);
                if(box.Name.Length>0)integer(row+32,text(box.Name)-row);
                integer(row+36,box.Critical?1:0);
                if(box.HitGroup.Length>0)integer(row+40,text(box.HitGroup)-row);
            }
        }
    }
}
