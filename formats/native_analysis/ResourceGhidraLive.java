// ReSource adapter that opens an analyzed project in Ghidra's own GUI and drives Ghidra's own Debugger.
// Arguments: <project .gpr> <session folder>. native_ghidra_live.py writes commands to <session>/command.json,
// this class reports to <session>/status.json. It never ends a process it did not start.
import ghidra.*;
import ghidra.app.services.*;
import ghidra.debug.api.ValStr;
import ghidra.debug.api.modules.*;
import ghidra.debug.api.target.Target;
import ghidra.debug.api.tracermi.*;
import ghidra.framework.main.AppInfo;
import ghidra.framework.model.*;
import ghidra.framework.plugintool.PluginTool;
import ghidra.program.model.listing.Program;
import ghidra.trace.model.Trace;
import ghidra.trace.model.TraceExecutionState;
import ghidra.trace.model.modules.TraceModule;
import ghidra.trace.model.target.TraceObject;
import ghidra.util.Swing;
import ghidra.util.task.TaskMonitor;
import com.google.gson.*;
import java.io.*;
import java.nio.channels.FileLock;
import java.nio.file.*;
import java.util.*;
import java.util.concurrent.TimeoutException;

public class ResourceGhidraLive implements GhidraLaunchable {
    private static final String TOOL = "Debugger"; // name of the tool Ghidra ships
    private static final long POLL_MS = 200;
    private static final long PATIENCE_MS = 10000; // same wait as Ghidra's own launcher; only decides when a hint shows

    private Path session;
    private JsonObject status;
    private String written = "";
    private PluginTool tool;
    private Program program;
    private Trace trace;
    private TraceRmiConnection connection;
    private TraceRmiLaunchOffer.LaunchResult result;
    private TraceObject game; // the process in the trace
    private boolean launched;
    private String targetName = "";
    private long gamePid;

    @Override
    public void launch(GhidraApplicationLayout layout, String[] args) throws Exception {
        Path gpr = Path.of(args[0]);
        session = Path.of(args[1]);
        // Held while Ghidra lives: RUT sees from the lock whether this session still exists.
        RandomAccessFile alive = new RandomAccessFile(session.resolve("alive.lock").toFile(), "rw");
        FileLock held = alive.getChannel().tryLock();
        for (int i = 0; held == null && i < 50; i++) { // RUT tests the lock by taking it for an instant
            Thread.sleep(POLL_MS / 10);
            held = alive.getChannel().tryLock();
        }
        if (held == null) throw new IOException("Another Ghidra already serves " + session);
        status = JsonParser.parseString(Files.readString(session.resolve("status.json"))).getAsJsonObject();
        status.addProperty("ghidraPid", ProcessHandle.current().pid());
        Thread worker = new Thread(() -> serve(gpr, alive), "ReSource Ghidra live");
        worker.setDaemon(true);
        new GhidraRun().launch(layout, new String[] { gpr.toString() });
        worker.start();
    }

    private void serve(Path gpr, RandomAccessFile alive) {
        while (true) {
            try {
                JsonObject command = take();
                if (command != null) run(gpr, command);
                else watch();
                Thread.sleep(POLL_MS);
            }
            catch (InterruptedException e) {
                return;
            }
            catch (Throwable e) {
                fail(e);
            }
            if (!alive.getChannel().isOpen()) return;
        }
    }

    private JsonObject take() throws IOException {
        Path file = session.resolve("command.json");
        if (!Files.isRegularFile(file)) return null;
        String text;
        try {
            text = Files.readString(file);
            Files.delete(file);
        }
        catch (FileSystemException e) {
            return null; // still being written; the next poll reads it
        }
        return JsonParser.parseString(text).getAsJsonObject();
    }

    private void run(Path gpr, JsonObject command) throws Exception {
        String action = command.get("action").getAsString();
        if (action.equals("attach") || action.equals("launch")) {
            if (connected()) throw new IllegalStateException("Detach from the current game first");
            status = JsonParser.parseString(Files.readString(session.resolve("status.json"))).getAsJsonObject();
            status.addProperty("ghidraPid", ProcessHandle.current().pid());
            connect(gpr, command);
            return;
        }
        if (!connected()) throw new IllegalStateException("No game is connected to Ghidra");
        switch (action) {
            case "resume" -> invoke("go");
            case "pause" -> invoke("interrupt");
            case "detach" -> {
                message("Detaching");
                pause();
                invoke("detach");
                boolean runs = ProcessHandle.of(gamePid).map(ProcessHandle::isAlive).orElse(false);
                end("detached", runs ? "Detached. The game keeps running." : "Detached. The game is no longer running.");
            }
            case "end" -> {
                if (!launched) throw new IllegalStateException("RUT did not start this game, so it will not end it");
                message("Ending the game");
                pause();
                invoke("kill");
                end("ended", "The game was ended.");
            }
            default -> throw new IllegalArgumentException("Unknown command " + action);
        }
    }

    // ---- connecting

    private void connect(Path gpr, JsonObject c) throws Exception {
        boolean launch = c.get("action").getAsString().equals("launch");
        launched = false;
        gamePid = 0;
        trace = null;
        game = null;
        result = null;
        connection = null;
        status.addProperty("launched", false);
        String sha = c.get("sha256").getAsString();
        Path image = Path.of(c.get("executable").getAsString());
        targetName = image.getFileName().toString();

        step("ghidra", "Open Ghidra", "Loading " + gpr.getFileName());
        long since = System.currentTimeMillis();
        while (AppInfo.getActiveProject() == null) {
            if (System.currentTimeMillis() - since > PATIENCE_MS)
                detail("Waiting for the project. Ghidra may be asking something in its own window.");
            Thread.sleep(POLL_MS);
        }
        Project project = AppInfo.getActiveProject();
        DomainFile file = find(project.getProjectData().getRootFolder(), sha);
        if (file == null)
            throw new IllegalStateException("The project " + project.getName() + " has no program for this exact file");
        done("Project " + project.getName());

        step("debugger", "Open the Debugger", file.getPathname());
        if (tool == null || !List.of(project.getToolServices().getRunningTools()).contains(tool)) {
            if (project.getLocalToolChest().getToolTemplate(TOOL) == null)
                throw new IllegalStateException("Ghidra's tool chest has no Debugger tool. In Ghidra use Tools, Import Default Tools.");
            tool = Swing.runNow(() -> project.getToolServices().launchTool(TOOL, List.of(file)));
            if (tool == null) throw new IllegalStateException("Ghidra could not open its Debugger tool");
        }
        ProgramManager programs = service(ProgramManager.class);
        Program opened = Swing.runNow(() -> programs.openProgram(file));
        if (opened == null) throw new IllegalStateException("Ghidra could not open " + file.getPathname());
        program = opened;
        done(file.getName() + " with its existing analysis");

        step("connect", launch ? "Start the game under the debugger" : "Attach to the game",
            launch ? image.toString() : targetName + ", process " + c.get("pid").getAsLong());
        String script = launch ? "local-dbgeng-ext.bat" : "local-dbgeng-attach.bat";
        TraceRmiLaunchOffer offer = service(TraceRmiLauncherService.class).getOffers(program).stream()
            .filter(o -> o.getConfigName().endsWith(script)).findFirst()
            .orElseThrow(() -> new IllegalStateException("This Ghidra has no " + script + " launcher"));
        Map<String, String> values = new LinkedHashMap<>();
        for (Map.Entry<String, JsonElement> e : c.getAsJsonObject("options").entrySet())
            values.put("env:" + e.getKey(), e.getValue().getAsString());
        Set<String> unknown = new TreeSet<>(values.keySet());
        unknown.removeAll(offer.getParameters().keySet());
        if (!unknown.isEmpty())
            throw new IllegalStateException("Ghidra's launcher " + script + " does not take " + String.join(", ", unknown));
        result = offer.launchProgram(TaskMonitor.DUMMY, new TraceRmiLaunchOffer.LaunchConfigurator() {
            @Override
            public Map<String, ValStr<?>> configureLauncher(TraceRmiLaunchOffer o, Map<String, ValStr<?>> arguments,
                    TraceRmiLaunchOffer.RelPrompt prompt) {
                Map<String, ValStr<?>> out = new HashMap<>(arguments);
                values.forEach((k, v) -> out.put(k, o.getParameters().get(k).decode(v)));
                return out;
            }
        });
        connection = result.connection();
        trace = result.trace();
        if (connection == null) throw new IllegalStateException(why(result));
        // Ghidra stops waiting after a fixed time, a large game can need longer: keep waiting while the debugger lives.
        while (trace == null) {
            if (connection.isClosed() || result.sessions().values().stream().anyMatch(TerminalSession::isTerminated))
                throw new IllegalStateException(why(result));
            String text = failure(result);
            if (text != null) throw new IllegalStateException(text);
            detail("Waiting for the debugger to stop the game");
            try {
                trace = connection.waitForTrace(1000);
            }
            catch (TimeoutException e) {
                // not there yet
            }
        }
        DebuggerTraceManagerService traces = service(DebuggerTraceManagerService.class);
        Swing.runNow(() -> {
            if (!traces.getOpenTraces().contains(trace)) traces.openTrace(trace);
            traces.activateTrace(trace);
        });
        launched = launch;
        // While the game is stopped: ask for its process id and make a closing Ghidra let go of the game, not end it.
        boolean keeps = keepGame();
        status.addProperty("launched", launched);
        status.addProperty("pid", gamePid);
        status.addProperty("executable", image.toString());
        status.addProperty("keepsGame", keeps);
        done("Process " + gamePid);

        step("map", "Match addresses", "Looking for " + targetName + " in the process");
        String base = align();
        done(base);
        status.addProperty("state", "connected");
        status.addProperty("running", false);
        message(keeps ? "Connected. The game is paused until you resume it."
            : "Connected. Detach before closing Ghidra, or Windows ends the game with it.");
    }

    private DomainFile find(DomainFolder folder, String sha) {
        for (DomainFile f : folder.getFiles()) {
            if (!Program.class.isAssignableFrom(f.getDomainObjectClass())) continue;
            String known = f.getMetadata().get("Executable SHA256");
            if (sha.equalsIgnoreCase(known)) return f;
        }
        for (DomainFolder f : folder.getFolders()) {
            DomainFile found = find(f, sha);
            if (found != null) return found;
        }
        return null;
    }

    /** Maps the analyzed program onto the module as loaded, whatever base Windows chose. */
    private String align() throws Exception {
        TraceModule module = null;
        long since = System.currentTimeMillis();
        while (module == null) {
            long snap = snap();
            for (TraceModule m : trace.getModuleManager().getLoadedModules(snap))
                if (stem(m.getName(snap)).equalsIgnoreCase(stem(targetName))) module = m;
            if (module != null) break;
            if (connection.isClosed()) throw new IllegalStateException("The debugger closed before listing the modules");
            if (System.currentTimeMillis() - since > PATIENCE_MS)
                throw new IllegalStateException("The debugger did not report the module " + targetName
                    + ". It stays connected; map it in Ghidra's Modules window, or detach.");
            Thread.sleep(POLL_MS);
        }
        DebuggerStaticMappingService maps = service(DebuggerStaticMappingService.class);
        long snap = snap();
        ModuleMapProposal proposal = maps.proposeModuleMap(module, snap, program);
        maps.addModuleMappings(proposal.computeMap().values(), TaskMonitor.DUMMY, true);
        long fixed = program.getImageBase().getOffset(), live = module.getBase(snap).getOffset();
        status.addProperty("staticBase", hex(fixed));
        status.addProperty("liveBase", hex(live));
        return fixed == live ? "Loaded at the analyzed address " + hex(live)
            : "Analyzed at " + hex(fixed) + ", loaded at " + hex(live);
    }

    private static String stem(String path) {
        String name = path.substring(Math.max(path.lastIndexOf('\\'), path.lastIndexOf('/')) + 1);
        int dot = name.lastIndexOf('.');
        return dot > 0 ? name.substring(0, dot) : name;
    }

    private static String hex(long value) {
        return "0x" + Long.toHexString(value);
    }

    // ---- the connected game

    private boolean connected() {
        return connection != null && !connection.isClosed() && trace != null;
    }

    private long snap() {
        return connection.getLastSnapshot(trace);
    }

    private TraceObject process() {
        if (game != null) return game.isAlive(snap()) ? game : null;
        String type = connection.getMethods().get("go").parameters().values().iterator().next().type().name();
        long snap = snap();
        return game = trace.getObjectManager().getAllObjects()
            .filter(o -> o.getSchema().getName().name().equals(type) && o.isAlive(snap)).findFirst().orElse(null);
    }

    private TraceExecutionState state() {
        TraceObject p = process();
        return p == null ? TraceExecutionState.TERMINATED : p.getExecutionState(snap());
    }

    private void invoke(String name) {
        RemoteMethod method = connection.getMethods().get(name);
        TraceObject p = process();
        if (method == null || p == null) throw new IllegalStateException("The debugger cannot " + name + " now");
        method.invoke(Map.of(method.parameters().keySet().iterator().next(), p));
    }

    private String python(String code) {
        return String.valueOf(connection.getMethods().get("execute").invoke(Map.of("cmd", code, "to_string", true))).trim();
    }

    /** Makes Windows let go of the game when the debugger closes, instead of ending it. Needs a stopped game. */
    private boolean keepGame() {
        JsonObject reply = JsonParser.parseString(python(
            "import json; from ghidradbg import util as _u; print(json.dumps(_u.dbg.run(lambda: dict("
                + "pid=_u.dbg._base._systems.GetCurrentProcessSystemId(), "
                + "keep=_u.dbg._base._client._cli.AddProcessOptions(1)))))")).getAsJsonObject(); // DEBUG_PROCESS_DETACH_ON_EXIT
        gamePid = reply.get("pid").getAsLong();
        return !reply.get("keep").isJsonNull() && reply.get("keep").getAsLong() == 0;
    }

    /** Detach and end only work on a stopped game. */
    private void pause() throws Exception {
        long since = System.currentTimeMillis();
        if (state() == TraceExecutionState.RUNNING) invoke("interrupt");
        while (state() == TraceExecutionState.RUNNING) {
            if (System.currentTimeMillis() - since > PATIENCE_MS)
                throw new IllegalStateException("The game did not stop for the debugger. Try Pause, then repeat this.");
            Thread.sleep(POLL_MS);
        }
    }

    private void watch() throws Exception {
        if (trace == null) return;
        if (connection.isClosed()) {
            end("detached", "The debugger connection closed.");
            return;
        }
        if (!"connected".equals(text("state"))) return;
        TraceExecutionState now = state();
        if (now == TraceExecutionState.TERMINATED) {
            end("ended", "The game closed.");
            return;
        }
        boolean running = now == TraceExecutionState.RUNNING;
        if (!status.has("running") || status.get("running").getAsBoolean() != running) {
            status.addProperty("running", running);
            message(running ? "The game is running." : "The game is paused.");
        }
    }

    private void end(String state, String text) {
        try {
            if (connection != null) connection.close();
            if (result != null) for (TerminalSession s : result.sessions().values()) s.terminate();
        }
        catch (IOException e) {
            text += " " + e.getMessage();
        }
        trace = null;
        game = null;
        connection = null;
        result = null;
        launched = false;
        status.addProperty("launched", false);
        status.remove("running");
        status.addProperty("state", state);
        message(text);
    }

    // ---- reporting

    private <T> T service(Class<T> type) {
        T found = tool.getService(type);
        if (found == null) throw new IllegalStateException("Ghidra's Debugger tool has no " + type.getSimpleName());
        return found;
    }

    /** The last error line the debugger printed, or null. */
    private static String failure(TraceRmiLaunchOffer.LaunchResult r) {
        String last = null;
        for (TerminalSession s : r.sessions().values())
            for (String line : s.content().split("\\R"))
                if (line.matches("\\s*[\\w.]*(Error|Exception)\\b.*")) last = line.trim();
        return last;
    }

    private static String why(TraceRmiLaunchOffer.LaunchResult r) {
        String text = failure(r);
        if (text != null) return text;
        return r.exception() == null ? "The debugger closed without an error message" : reason(r.exception());
    }

    private static String reason(Throwable e) {
        while (e.getCause() != null) e = e.getCause();
        return e.getMessage() == null ? e.toString() : e.getMessage();
    }

    private String text(String key) {
        return status.has(key) ? status.get(key).getAsString() : "";
    }

    private JsonObject current() {
        JsonArray steps = status.getAsJsonArray("steps");
        return steps.isEmpty() ? null : steps.get(steps.size() - 1).getAsJsonObject();
    }

    private void step(String id, String name, String detail) {
        JsonObject s = new JsonObject();
        s.addProperty("id", id);
        s.addProperty("name", name);
        s.addProperty("state", "active");
        s.addProperty("detail", detail);
        status.getAsJsonArray("steps").add(s);
        message(name);
    }

    private void detail(String text) {
        current().addProperty("detail", text);
        save();
    }

    private void done(String text) {
        current().addProperty("state", "done");
        detail(text);
    }

    private void message(String text) {
        status.addProperty("message", text);
        save();
    }

    private void fail(Throwable e) {
        e.printStackTrace();
        JsonObject s = current();
        if (s != null && s.get("state").getAsString().equals("active")) {
            s.addProperty("state", "failed");
            s.addProperty("detail", reason(e));
            // A stopped game stays reachable: the user can still resume, detach or map it by hand.
            status.addProperty("state", connected() ? "connected" : "failed");
            if (!connected() && result != null) {
                // The debugger may already hold the game, and closing it would then end the game.
                boolean safe = connection == null || connection.isClosed();
                try {
                    safe = safe || keepGame();
                }
                catch (RuntimeException unknown) {
                    // not known to be safe
                }
                if (safe) end("failed", reason(e));
                else {
                    message(reason(e) + ". The debugger's terminal stays open in Ghidra, because closing it could end the game.");
                    return;
                }
            }
        }
        message(reason(e));
    }

    private void save() {
        String text = status.toString();
        if (text.equals(written)) return;
        Path temporary = session.resolve("status.json.java");
        for (int attempt = 0; attempt < 50; attempt++) { // a reader blocks the replace for an instant
            try {
                Files.writeString(temporary, text);
                Files.move(temporary, session.resolve("status.json"), StandardCopyOption.REPLACE_EXISTING,
                    StandardCopyOption.ATOMIC_MOVE);
                written = text;
                return;
            }
            catch (IOException e) {
                try {
                    Thread.sleep(20);
                }
                catch (InterruptedException stop) {
                    return;
                }
            }
        }
    }
}
