"""What the operating system of each Titan says: the conversations of the source game and the sounds of every voice, as a script."""

import titan_npcs

EVENT = 'diag_gs_titan'  # + the voice + '_' + the conversation; the scripts of the source game build the name this way
DEFAULT = 'ion'  # the voice of a class that names none
CHARACTER, PRIME = 'titancharactername', 'isprime'
PREFIX = 'ResourceTF2TitanVoiceData_'


def voices(rows):
    """The voices of these classes, in order. A Prime Titan has a voice of its own."""
    out = set()
    for row in rows:
        values = {key.casefold(): value for key, value in {**row['settings']['top'], **row['settings']['global']}.items()}
        out.add((values.get(CHARACTER) or DEFAULT).casefold() + ('_prime' if titan_npcs._flag(row, PRIME) == 'true' else ''))
    return sorted(out)


def lines(names, conversations, events):
    """{voice: {conversation: event}} of the sounds that the source game has."""
    have = {event.casefold(): event for event in events}
    found = {voice: {c: have[key] for c in conversations if (key := f'{EVENT}{voice}_{c}'.casefold()) in have} for voice in names}
    return {voice: rows for voice, rows in found.items() if rows}


def conversations_script(conversations):
    """The conversations that a Titan of any game can have with its Pilot."""
    quote = titan_npcs.quote
    out = [f'global function {PREFIX}Conversations', '',
           'global struct ResourceTF2TitanConversation', '{', '\tstring name', '\tint priority', '\tfloat debounce', '}', '']
    return '\n'.join(out + titan_npcs._list('ResourceTF2TitanConversation', PREFIX + 'Conversations',
                                            [[f'name = {quote(row["conversationname"])}', f'priority = {int(row["priority"])}', f'debounce = {float(row["debounce"])}']
                                             for row in conversations]))


def lines_script(prefix, spoken):
    """The sounds of each voice. The names are written out in full: the sound step brings what a script names and changes a name that is taken."""
    quote = titan_npcs.quote
    out = [f'global function {prefix}Voices', f'global function {prefix}Of', '', *titan_npcs._values('string', prefix + 'Voices', [quote(v) for v in spoken])]
    out += [f'table<string, string> function {prefix}Of( string voice )', '{', '\ttable<string, string> lines', '\tswitch ( voice )', '\t{']
    for voice, rows in spoken.items():
        out += [f'\t\tcase {quote(voice)}:', *(f'\t\t\tlines[ {quote(c.lower())} ] <- {quote(event)}' for c, event in rows.items()), '\t\t\tbreak', '']
    return '\n'.join([*out, '\t}', '', '\treturn lines', '}', ''])
