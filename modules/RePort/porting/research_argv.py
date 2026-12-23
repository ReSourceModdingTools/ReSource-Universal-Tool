"""Pass long native ReSearch CLI requests through the ReSearch argument file."""

import json
import subprocess


def command(args, response):
    # Keep a single dependency graph even when CreateProcess cannot fit argv.
    args = list(map(str, args))
    if len(subprocess.list2cmdline(args).encode('utf-16-le')) >= 32767 * 2:
        response.write_text(json.dumps(args[1:], ensure_ascii=False), encoding='utf-8')
        args = [args[0], '--retriever-argv', response]
    return args
