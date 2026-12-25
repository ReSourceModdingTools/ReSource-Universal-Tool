"""Pass long ReSearch and worker requests through an argument file."""

import json
import subprocess


def command(args, response, *, option='--retriever-argv', program=1):
    """args as they are, or the first `program` of them, `option` and a file with the rest."""
    # Keep a single dependency graph even when CreateProcess cannot fit argv.
    args = list(map(str, args))
    if len(subprocess.list2cmdline(args).encode('utf-16-le')) >= 32767 * 2:
        response.write_text(json.dumps(args[program:], ensure_ascii=False), encoding='utf-8')
        args = [*args[:program], option, str(response)]
    return args
