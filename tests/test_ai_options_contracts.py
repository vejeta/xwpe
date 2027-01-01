"""Options > AI: the clauses the other suites left unguarded.

test_ai_options.py drives the dialog, test_ai_options_persist.py reads what it
writes and test_ai_options_render.py checks how it is drawn.  Each of those
left a clause of the spec asserted by nobody: the Enable box reading the SAVED
bit (not an environment override), the environment beating the file for the
backend and model, every radio label on screen, the "(backend default)" model
caption, the picker's hint and highlight, the dialog staying put under the
picker, text fields surviving a model pick, the Alt-A menu having no Model row,
the key field pre-filled from the key file, the key file's 0600 mode, a
provider pick moving the Backend radio, and the Advanced dialog's fields.
This file holds exactly those, one small test per clause.

Every test seeds $HOME/.config/xwpe/xwperc (and a key file where needed)
before launch, then reads the rendered screen or the files on disk.  The
backends used are Claude CLI (static model list, no network) and the mock.
"""
import os
import stat
import subprocess

import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, WPE_BIN, row_with, title_pos, checkbox_mark, wait_sandbox_line

pytestmark = requires("enable-ai")

SEED = "int main(void){return 0;}\n"
ENTER = "\r"
ESC = "\033"
DOWN = "\033[B"
TITLE = "AI settings"
ENABLE_LABEL = "Enable AI assistant"
MODEL_ROW = "Model (Alt-M)"
NO_MODEL = "(backend default)"
PICKER_HINT = "Up/Dn move  PgUp/PgDn page  Enter ok  Esc cancel"
BACKEND_LABELS = ("Claude CLI", "Local server", "Other server (URL)", "Claude API")
PERMISSION_LABELS = ("Ask each action", "Auto-accept edits", "Auto (skip asks)")
OPTIONS2_AI_ENABLE = 0x0200          # the Enable box's bit in [General] Options2
OPTIONS2_BASE = 152                  # a saved Options2 with the Enable bit clear


def alt(ch):
    """The Alt-<ch> key sequence (ESC-prefixed, as the dialog accelerators are)."""
    return "\033" + ch


# -- config on disk -----------------------------------------------------------

def cfg_dir(home):
    d = os.path.join(home, ".config", "xwpe")
    os.makedirs(d, exist_ok=True)
    return d


def xwperc_path(home):
    return os.path.join(cfg_dir(home), "xwperc")


def write_xwperc(home, programming, general=()):
    """Seed ~/.config/xwpe/xwperc with [General] and [Programming] lines."""
    lines = []
    if general:
        lines.append("[General]")
        lines.extend(general)
    lines.append("[Programming]")
    lines.extend(programming)
    with open(xwperc_path(home), "w") as fh:
        fh.write("\n".join(lines) + "\n")


def read_xwperc(home):
    with open(xwperc_path(home)) as fh:
        return fh.read()


def xwperc_value(text, key):
    """The value of the first 'key : value' line, '' if empty, None if absent."""
    for line in text.splitlines():
        if line.startswith(key + " :"):
            return line[len(key) + 2:].strip()
    return None


def key_file_path(home, provider=None):
    name = "openai-api-key" + ("-" + provider if provider else "")
    return os.path.join(cfg_dir(home), name)


def write_key_file(home, secret, provider=None):
    with open(key_file_path(home, provider), "w") as fh:
        fh.write(secret + "\n")


# -- driving the dialog -------------------------------------------------------

def session(tmp_path, home, **env_extra):
    """A wpe session whose config lives under `home`; XDG_CONFIG_HOME blanked
    so the file is ~/.config/xwpe/xwperc, OPENAI_API_KEY blanked so no outside
    key shadows the key files under test.  No XWPE_AI_* unless passed."""
    env = {"HOME": home, "XDG_CONFIG_HOME": "", "OPENAI_API_KEY": ""}
    env.update(env_extra)
    return WpeSession(str(tmp_path), SEED, env_extra=env)


def open_dialog(s):
    """Options > AI; returns the rendered rows."""
    s.key(ALT.OPTIONS, delay=0.5)
    s.key("i", delay=0.6)
    disp = wait_sandbox_line(s)          # the sandbox line is written when the editor's probe ends
    assert any(TITLE in ln for ln in disp), "the AI settings dialog did not open:\n" + "\n".join(disp)
    return disp


def press_ok(s):
    s.key(alt("o"), delay=0.8)
    s._drain(0.4)


def press_cancel(s):
    s.key(ESC, delay=0.6)


def type_text(s, text):
    for ch in text:
        s.key(ch, delay=0.03)


def radio_marked(disp, label):
    """True when the radio whose caption starts with `label` is the marked one."""
    return any(("(*) " + label) in ln for ln in disp)


def marked_count(disp, labels):
    """How many of `labels` are drawn as the marked radio."""
    return sum(1 for lb in labels if radio_marked(disp, lb))


def text_bg(s, needle, below=-1):
    """(row, background) of the first cell of `needle` on screen under row
    `below`; the row index is -1 when the text is absent."""
    rows = s.display(drain=0)
    for y, ln in enumerate(rows):
        if y <= below:
            continue
        x = ln.find(needle)
        if x >= 0:
            return y, s.cell_bg(y, x)
    return -1, None


# -- tests --------------------------------------------------------------------

# @scenario SC-ai-options-05
@pytest.mark.parametrize("bit_set", [True, False], ids=["set", "clear"])
def test_enable_box_reflects_saved_bit(tmp_path, bit_set):
    # No XWPE_AI_ENABLE: the box can only be reading bit 0x0200 of the saved
    # Options2.  With the bit set it opens [X]; with it clear, [ ].
    home = str(tmp_path / "home")
    value = OPTIONS2_BASE | OPTIONS2_AI_ENABLE if bit_set else OPTIONS2_BASE
    write_xwperc(home, ["AIBackend : 4", "AIPolicy : ask"],
                 general=["Options2 : %d" % value])
    with session(tmp_path, home) as s:
        open_dialog(s)
        mark = checkbox_mark(s, ENABLE_LABEL)
        press_cancel(s)
    want = "[X]" if bit_set else "[ ]"
    assert mark == want, \
        "Options2 = %d (bit 0x0200 %s) opened the Enable box as %r, expected %r" \
        % (value, "set" if bit_set else "clear", mark, want)


# @scenario SC-ai-options-50
def test_env_backend_and_model_override_file(tmp_path):
    # The file says Ollama + qwen3:8b; XWPE_AI_BACKEND / XWPE_AI_MODEL say Claude
    # CLI + sonnet.  The dialog shows the environment's values, not the file's.
    home = str(tmp_path / "home")
    write_xwperc(home, ["AIBackend : 0", "AIModel : qwen3:8b", "AIPolicy : ask"])
    with session(tmp_path, home, XWPE_AI_ENABLE="1",
                 XWPE_AI_BACKEND="claudecli", XWPE_AI_MODEL="sonnet") as s:
        disp = open_dialog(s)
        model_row = row_with(s, MODEL_ROW)
        press_cancel(s)
    joined = "\n".join(disp)
    assert radio_marked(disp, "Claude CLI"), \
        "XWPE_AI_BACKEND=claudecli did not win over AIBackend : 0:\n" + joined
    assert not radio_marked(disp, "Local server"), \
        "the file's backend (a local server) is still the marked radio:\n" + joined
    assert "sonnet" in model_row, \
        "XWPE_AI_MODEL=sonnet is not on the Model button: %r" % model_row
    assert "qwen3:8b" not in joined, \
        "the file's model (qwen3:8b) is still shown:\n" + joined


# @scenario SC-ai-options-04
def test_dialog_lists_every_backend_and_permission_label(tmp_path):
    # All four backend labels and all three permission labels are on screen,
    # Backend and Permission head the same row (side by side), and exactly one
    # radio of each group is marked: the saved one.
    home = str(tmp_path / "home")
    write_xwperc(home, ["AIBackend : 4", "AIPolicy : edits"])
    with session(tmp_path, home) as s:
        disp = open_dialog(s)
        press_cancel(s)
    joined = "\n".join(disp)
    for label in BACKEND_LABELS + PERMISSION_LABELS:
        assert label in joined, "the dialog does not list %r:\n%s" % (label, joined)
    assert any("Backend:" in ln and "Permission:" in ln for ln in disp), \
        "Backend and Permission are not side by side:\n" + joined
    assert radio_marked(disp, "Claude CLI") and marked_count(disp, BACKEND_LABELS) == 1, \
        "AIBackend : 4 should mark Claude CLI and nothing else:\n" + joined
    assert radio_marked(disp, "Auto-accept edits") and marked_count(disp, PERMISSION_LABELS) == 1, \
        "AIPolicy : edits should mark Auto-accept edits and nothing else:\n" + joined


# @scenario SC-ai-options-06
def test_model_caption_is_backend_default_without_a_model(tmp_path):
    # No AIModel in the file and no XWPE_AI_MODEL: the Model button says
    # "(backend default)".  With a model saved it shows that name instead.
    home = str(tmp_path / "none")
    write_xwperc(home, ["AIBackend : 4", "AIPolicy : ask"])
    with session(tmp_path, home) as s:
        open_dialog(s)
        none_row = row_with(s, MODEL_ROW)
        press_cancel(s)
    assert NO_MODEL in none_row, \
        "the Model button does not read %r with no model: %r" % (NO_MODEL, none_row)

    named = str(tmp_path / "named")
    write_xwperc(named, ["AIBackend : 4", "AIModel : sonnet", "AIPolicy : ask"])
    with session(tmp_path, named) as s:
        open_dialog(s)
        named_row = row_with(s, MODEL_ROW)
        press_cancel(s)
    assert "sonnet" in named_row and NO_MODEL not in named_row, \
        "the Model button does not show the saved model alone: %r" % named_row


# @scenario SC-ai-options-19
def test_picker_hint_and_in_use_model_highlighted(tmp_path):
    # Alt-M on Claude CLI with opus in use: the picker's hint row reads exactly
    # the documented keys, and the opus row is drawn with a background that
    # differs from its neighbour's, i.e. it is the highlighted (preselected) one.
    home = str(tmp_path / "home")
    write_xwperc(home, ["AIBackend : 4", "AIModel : opus", "AIPolicy : ask"])
    with session(tmp_path, home) as s:
        open_dialog(s)
        s.key(alt("m"), delay=0.8)
        pick = s.display()
        # The picker drops down from the Model field, and that field's own
        # caption shows the model in use, so the picker's rows are the ones
        # under its title row and not the first ones on the screen.
        box = next((y for y, ln in enumerate(pick) if "available)" in ln), -1)
        assert box >= 0, "the picker has no title row:\n" + "\n".join(pick)
        cur_row, cur_bg = text_bg(s, "opus", box)
        other_row, other_bg = text_bg(s, "sonnet", box)
        s.key(ESC, delay=0.4)
        press_cancel(s)
    joined = "\n".join(pick)
    assert "Model (" in joined and "available)" in joined, "the picker did not open:\n" + joined
    assert PICKER_HINT in joined, \
        "the picker's hint does not read %r:\n%s" % (PICKER_HINT, joined)
    assert cur_row >= 0 and other_row >= 0 and abs(cur_row - other_row) == 1, \
        "opus and sonnet are not adjacent picker rows (%d, %d):\n%s" % (cur_row, other_row, joined)
    assert cur_bg != other_bg, \
        "the in-use model opus is not highlighted (bg %r, same as sonnet):\n%s" % (cur_bg, joined)


# @scenario SC-ai-options-20
def test_picker_leaves_dialog_where_it_was(tmp_path):
    # The title's (row, col) is where the dialog IS.  It must be identical after
    # the picker is closed with Esc and again after a pick with Enter, and the
    # dialog's own content stays visible under the open picker.
    home = str(tmp_path / "home")
    write_xwperc(home, ["AIBackend : 4", "AIModel : sonnet", "AIPolicy : ask"])
    with session(tmp_path, home) as s:
        open_dialog(s)
        before = title_pos(s, TITLE)
        s.key(alt("m"), delay=0.8)
        under = "\n".join(s.display())
        s.key(ESC, delay=0.5)
        after_esc = title_pos(s, TITLE)
        s.key(alt("m"), delay=0.8)
        s.key(DOWN, delay=0.3)
        s.key(ENTER, delay=0.7)
        after_pick = title_pos(s, TITLE)
        picked = row_with(s, MODEL_ROW)
        press_cancel(s)
    assert before is not None, "no dialog title before the picker"
    assert "Containment:" in under and "Cancel" in under, \
        "the dialog was erased under the picker:\n" + under
    assert after_esc == before, \
        "the dialog moved after Esc closed the picker: %r -> %r" % (before, after_esc)
    assert after_pick == before, \
        "the dialog moved after a pick: %r -> %r" % (before, after_pick)
    assert "sonnet" not in picked, "Down + Enter did not pick a different model: %r" % picked


# @scenario SC-ai-options-23
def test_model_pick_keeps_text_fields(tmp_path):
    # Enable ticked, Endpoint / CA file / key filled from disk: after Alt-M, Down,
    # Enter every one of them still shows its value and Enable is still [X].
    home = str(tmp_path / "home")
    endpoint = "http://keep.test:1234/v1"
    cafile = "/keep/ca.pem"
    secret = "sk-keep-me-1"
    write_xwperc(home, ["AIBackend : 4", "AIModel : sonnet", "AIEndpoint : " + endpoint,
                        "AICAFile : " + cafile, "AIPolicy : ask"])
    write_key_file(home, secret)
    with session(tmp_path, home) as s:
        open_dialog(s)
        s.key(alt("e"), delay=0.4)
        assert checkbox_mark(s, ENABLE_LABEL) == "[X]", "Alt-E did not tick Enable"
        s.key(alt("m"), delay=0.8)
        s.key(DOWN, delay=0.3)
        s.key(ENTER, delay=0.7)
        after = s.display()
        fields = {"Endpoint": row_with(s, "Endpoint (Alt-U)"),
                  "CA file": row_with(s, "CA file (Alt-C)"),
                  "API key": row_with(s, "API key (Alt-K)"),
                  "Model": row_with(s, MODEL_ROW)}
        mark = checkbox_mark(s, ENABLE_LABEL)
        press_cancel(s)
    joined = "\n".join(after)
    assert "sonnet" not in fields["Model"], \
        "the pick did not change the model: %r" % fields["Model"]
    assert mark == "[X]", "the pick cleared the Enable box:\n" + joined
    assert endpoint in fields["Endpoint"], \
        "the pick lost the Endpoint field: %r" % fields["Endpoint"]
    assert cafile in fields["CA file"], \
        "the pick lost the CA file field: %r" % fields["CA file"]
    assert secret in fields["API key"], \
        "the pick lost the API key field: %r" % fields["API key"]


# @scenario SC-ai-options-28
def test_ai_menu_has_no_model_row(tmp_path):
    # The Alt-A menu offers "AI settings..." and no row of its own for the
    # model: the picker is reached only through the dialog's Alt-M.
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock"}
    with WpeSession(str(tmp_path), "hello\n", filename="notes.txt", env_extra=env) as s:
        s.key(ALT.AI, delay=0.8)
        disp = s.display()
        s.key(ESC, delay=0.3)
    first = next((i for i, ln in enumerate(disp) if "Ask (chat)" in ln), -1)
    last = next((i for i, ln in enumerate(disp) if "AI settings..." in ln), -1)
    assert 0 <= first < last, "the Alt-A menu did not open:\n" + "\n".join(disp)
    menu = disp[first:last + 1]
    assert any("Permission policy:" in ln for ln in menu), "no Permission policy row:\n" + "\n".join(menu)
    assert not any("Model" in ln or "model" in ln for ln in menu), \
        "the Alt-A menu still has a Model row:\n" + "\n".join(menu)


# @scenario SC-ai-options-32
def test_key_field_prefilled_with_stored_key(tmp_path):
    # A key already in openai-api-key is shown in the API key field on open, so
    # the user can see that a key is set.
    home = str(tmp_path / "home")
    secret = "sk-stored-prefill-1"
    write_xwperc(home, ["AIBackend : 1", "AIEndpoint : http://127.0.0.1:1/v1", "AIPolicy : ask"])
    write_key_file(home, secret)
    with session(tmp_path, home) as s:
        open_dialog(s)
        row = row_with(s, "API key (Alt-K)")
        press_cancel(s)
    assert secret in row, "the API key field is not pre-filled with the stored key: %r" % row


# @scenario SC-ai-options-long-values
def test_ok_keeps_a_long_key_address_and_list_whole(tmp_path):
    """A token of a login service is some thousand bytes, and a list of hosts can be long.  The fields
    open with them; Ok on both dialogs, with nothing typed, leaves each as it was."""
    home = str(tmp_path / "home")
    secret = "sk-" + "".join("k%04d" % i for i in range(300))
    address = "http://127.0.0.1:1/" + "/".join("p%02d" % i for i in range(80)) + "/v1"
    hosts = ", ".join("host%02d.example.org" % i for i in range(40))
    write_xwperc(home, ["AIBackend : 1", "AIEndpoint : " + address, "AIPolicy : ask", "AIEgressHosts : " + hosts])
    write_key_file(home, secret)
    with session(tmp_path, home) as s:
        open_dialog(s)
        open_advanced(s)
        press_ok(s)
        press_ok(s)
    saved = read_xwperc(home)
    with open(key_file_path(home)) as fh:
        assert fh.read().split("\n")[0] == secret, "Ok cut the key in its file"
    assert xwperc_value(saved, "AIEndpoint") == address, "Ok cut the address"
    assert xwperc_value(saved, "AIEgressHosts") == hosts, "Ok cut the list of hosts"


# @scenario SC-ai-options-long-key-typed
def test_a_long_key_pasted_in_the_field_is_kept_whole(tmp_path):
    """A new key of some thousand bytes: Ok writes it to its file.  Over 1022 bytes it was not kept."""
    home = str(tmp_path / "home")
    secret = "sk-" + "".join("k%04d" % i for i in range(600))
    write_xwperc(home, ["AIBackend : 1", "AIEndpoint : http://127.0.0.1:1/v1", "AIPolicy : ask"])
    with session(tmp_path, home) as s:
        open_dialog(s)
        s.key(alt("k"), delay=0.5)
        s.key("\033[200~" + secret + "\033[201~", delay=0.8)
        press_ok(s)
    path = key_file_path(home)
    assert os.path.exists(path), "Ok did not write the key file"
    with open(path) as fh:
        assert fh.read() == secret + "\n# for http://127.0.0.1:1/v1\n"


def _words(prefix, size):
    """@prefix and more letters, @size in all."""
    return (prefix + "abcdefghi/" * (size // 10 + 1))[:size]


# @scenario SC-ai-options-field-room
@pytest.mark.parametrize("name,key,prefix,size,advanced", [
    ("AIEndpoint", "u", "http://127.0.0.1:1/", 255, False), ("AICAFile", "c", "/ca/", 511, False),
    ("AIModelFallback", "m", "m", 255, True), ("AIEditHook", "h", "true ", 511, True),
    ("AIEgressHosts", "l", "h.example.org,", 511, True)])
@pytest.mark.parametrize("more", ["Z", "Z" * 3000], ids=["one-letter", "3000-letters"])
def test_a_field_of_the_ai_settings_takes_more_whatever_is_set(tmp_path, name, key, prefix, size, advanced, more):
    """A value that filled its field to the last byte took no letter more, and none took a long paste."""
    home = str(tmp_path / "home")
    value = _words(prefix, size)
    write_xwperc(home, ["AIBackend : 1", "AIPolicy : ask", "%s : %s" % (name, value)])
    with session(tmp_path, home) as s:
        open_dialog(s)
        if advanced:
            open_advanced(s)
        s.key(alt(key), delay=0.4)
        s.key("\033[F", delay=0.3)                       # End
        s.key("\033[200~" + more + "\033[201~", delay=0.6)
        press_ok(s)
        if advanced:
            press_ok(s)
    assert xwperc_value(read_xwperc(home), name) == value + more


HIS = "http://127.0.0.1:1"
FAR = "http://model-host.invalid:1"
BACKEND_CLI = 4                      # AIBackend of the Claude CLI, which leaves the Endpoint as it was
BEHIND_A_PROXY = "http://127.0.0.1:1/models-here"
ASKED_AT = ": Ollama is asked at "


def _address_after_ok(tmp_path, backend, address, choose_local=False, typed=""):
    """Ok on a dialog that opens with @address: (the saved address, the bottom row)."""
    local = "( ) Local server"
    home = str(tmp_path / "home")
    write_xwperc(home, ["AIBackend : %d" % backend, "AIEndpoint : " + address, "AIPolicy : ask"])
    with session(tmp_path, home) as s:
        open_dialog(s)
        if typed:
            s.key(alt("u"), delay=0.4)
            s.key(typed, delay=0.4)                     # the first letter takes the place of what is there
            s.key("\033[Z", delay=0.4)
        if choose_local:
            row, col = next((y, r.index(local)) for y, r in enumerate(s.display()) if local in r)
            s.key("\033[<0;%d;%dM\033[<0;%d;%dm" % (col + 2, row + 1, col + 2, row + 1), delay=0.5)
            assert radio_marked(s.display(), "Local server"), "\n".join(s.display())
        press_ok(s)
        said = s.display()[-1]
    return xwperc_value(read_xwperc(home), "AIEndpoint"), said


# @scenario SC-ai-options-ollama-query
@pytest.mark.parametrize("address", [
    HIS + "?team=7", HIS + "/?team=7", HIS + "/?team=" + "t" * 485, HIS + "/?team=" + "t" * 600,
    HIS + "?team=" + "t" * 5000, BEHIND_A_PROXY, BEHIND_A_PROXY + "/v1", HIS + "/v1beta", "http://" + "h" * 300 + ":1",
    "127.0.0.1:1", "127.0.0.1:1/v1", "http://127.0.0.1:port"],
    ids=["query", "slash-query", "485", "600", "5000", "proxy", "proxy-v1", "v1beta", "long-host", "no-scheme",
         "no-scheme-v1", "bad-port"])
def test_ok_keeps_the_address_of_his_ollama(tmp_path, address):
    """A query, the path of a proxy, or an address the editor cannot read: whatever its length it is the user's."""
    saved, said = _address_after_ok(tmp_path, 0, address)
    assert saved == address and ASKED_AT not in said, (saved, said)


# @scenario SC-ai-options-ollama-root
@pytest.mark.parametrize("tail,left", [("/v1", ""), ("/v1/", ""), ("/v1?team=7", "/?team=7")])
@pytest.mark.parametrize("his,backend", [(HIS, 0), ("http://127.0.0.2:11434", BACKEND_CLI)],
                         ids=["was-ollama", "ollamas-port"])
def test_the_root_of_another_kind_of_server_is_taken_off_and_said(tmp_path, tail, left, his, backend):
    """/v1 is what another kind of server has at its root: his host stays, and the bottom row says what is asked."""
    saved, said = _address_after_ok(tmp_path, backend, his + tail, choose_local=backend != 0)
    assert saved == his + left, saved
    assert "/v1 is taken off" + ASKED_AT + (his + left)[:20] in said, said


# @scenario SC-ai-options-ollama-list
def test_the_model_list_asks_his_host_and_the_field_shows_it(tmp_path):
    """Alt-M lists before Ok: the field shows the address that was asked, without the other servers' /v1."""
    home = str(tmp_path / "home")
    write_xwperc(home, ["AIBackend : 0", "AIEndpoint : " + HIS + "/v1", "AIPolicy : ask"])
    with session(tmp_path, home) as s:
        open_dialog(s)
        s.key(alt("m"), delay=1.5)
        s.key(ESC, delay=0.6)                           # the box that says why there is no list
        field = row_with(s, "Endpoint (Alt-U)")
        press_cancel(s)
    assert HIS in field and "/v1" not in field, field


# @scenario SC-ai-options-ollama-list
def test_an_address_the_model_list_changed_is_said_after_ok(tmp_path):
    """Alt-M changes the address while the box is up, where the next key wipes the bar: Ok says it again."""
    home = str(tmp_path / "home")
    write_xwperc(home, ["AIBackend : 0", "AIEndpoint : " + HIS + "/v1", "AIPolicy : ask"])
    with session(tmp_path, home) as s:
        open_dialog(s)
        s.key(alt("m"), delay=1.5)
        s.key(ESC, delay=0.6)                           # the box that says why there is no list
        press_ok(s)
        said = s.display()[-1]
    assert "/v1 is taken off" + ASKED_AT + HIS[:20] in said, said


# @scenario SC-ai-options-ollama-chosen
@pytest.mark.parametrize("address", [FAR + "/openai/v1", FAR + "/v1", "https://api.other.invalid/v1",
                                     "https://api.other.invalid"],
                         ids=["longer-path", "root", "root-far-host", "bare-far-host"])
def test_choosing_ollama_leaves_another_providers_address_and_says_so(tmp_path, address):
    """What he asks the local server never goes to the provider he had before."""
    saved, said = _address_after_ok(tmp_path, 1, address, choose_local=True)
    assert saved == "http://localhost:11434", saved
    assert "The address was another server's" + ASKED_AT + saved in said, said


# @scenario SC-ai-options-ollama-query
def test_an_address_he_writes_while_he_chooses_ollama_is_his(tmp_path):
    saved, said = _address_after_ok(tmp_path, 1, FAR + "/openai/v1", choose_local=True, typed=BEHIND_A_PROXY)
    assert saved == BEHIND_A_PROXY and ASKED_AT not in said, (saved, said)


# @scenario SC-ai-options-where
@pytest.mark.parametrize("backend,address,row", [
    (0, "http://localhost:11434", "Local server"), (1, "http://127.0.0.1:8080/v1", "Local server"),
    (1, "http://[::1]:20128/v1", "Local server"), (0, "http://box.invalid:11434", "Other server (URL)"),
    (1, "https://api.groq.com/openai/v1", "Other server (URL)")],
    ids=["ollama", "llama.cpp", "ipv6", "ollama-elsewhere", "groq"])
def test_saved_settings_open_on_where_the_server_is_and_ok_keeps_them(tmp_path, backend, address, row):
    """The file of an earlier editor means what it meant: the mark tells the place, Ok changes neither number."""
    home = str(tmp_path / "home")
    write_xwperc(home, ["AIBackend : %d" % backend, "AIEndpoint : " + address, "AIModel : m", "AIPolicy : ask"])
    with session(tmp_path, home) as s:
        shown = open_dialog(s)
        press_ok(s)
    saved = read_xwperc(home)
    assert radio_marked(shown, row), "\n".join(shown)
    assert [xwperc_value(saved, k) for k in ("AIBackend", "AIEndpoint", "AIModel")] == [str(backend), address, "m"]


# @scenario SC-ai-options-where
@pytest.mark.parametrize("typed", ["http://127.0.0.1:8080/v1", "http://127.0.0.1:8080", "http://localhost:20128"])
def test_the_address_of_a_local_server_that_is_no_ollama_is_kept_and_asked_in_its_protocol(tmp_path, typed):
    """Local server marked, llama.cpp's or OmniRoute's address typed, Ok: nothing is taken off it."""
    home = str(tmp_path / "home")
    write_xwperc(home, ["AIBackend : 0", "AIEndpoint : http://localhost:11434", "AIPolicy : ask"])
    with session(tmp_path, home) as s:
        open_dialog(s)
        s.key(alt("u"), delay=0.4)
        s.key(typed, delay=0.4)
        press_ok(s)
    saved = read_xwperc(home)
    assert (xwperc_value(saved, "AIBackend"), xwperc_value(saved, "AIEndpoint")) == ("1", typed), saved


# @scenario SC-ai-options-33
# @scenario SC-ai-runtime-11
def test_key_file_written_with_mode_0600(tmp_path):
    # The key file a typed key lands in is private to the user: mode 0600.
    home = str(tmp_path / "home")
    secret = "sk-mode-check-600"
    write_xwperc(home, ["AIBackend : 1", "AIEndpoint : http://127.0.0.1:1/v1", "AIPolicy : ask"])
    with session(tmp_path, home) as s:
        open_dialog(s)
        s.key(alt("k"), delay=0.5)
        type_text(s, secret)
        assert secret in row_with(s, "API key"), "the key was not typed into the field"
        press_ok(s)
    path = key_file_path(home)
    assert os.path.exists(path), "Ok did not write the key file"
    mode = stat.S_IMODE(os.stat(path).st_mode)
    assert mode == 0o600, "the key file has mode %o, expected 0600" % mode


# @scenario SC-ai-options-36
def test_provider_pick_switches_backend_radio_and_fields(tmp_path):
    # Seeded on Ollama, picking a profile moves the Backend radio to
    # Other server and fills Endpoint, Model and CA file from the profile;
    # Ok then saves AIBackend : 1.
    home = str(tmp_path / "home")
    endpoint = "https://api.groq.com/openai/v1"
    model = "openai/gpt-oss-120b"
    cafile = "/ca/groq.pem"
    write_xwperc(home, ["AIBackend : 0", "AIEndpoint : http://localhost:11434",
                        "AIProvider : groq|%s|%s|%s" % (endpoint, model, cafile),
                        "AIPolicy : ask"])
    with session(tmp_path, home) as s:
        disp = open_dialog(s)
        assert radio_marked(disp, "Local server"), "the seeded backend is not marked:\n" + "\n".join(disp)
        s.key(alt("v"), delay=1.0)
        s.key(ENTER, delay=0.8)                      # the first entry: groq
        picked = s.display()
        fields = {"Endpoint": row_with(s, "Endpoint (Alt-U)"),
                  "CA file": row_with(s, "CA file (Alt-C)"),
                  "Model": row_with(s, MODEL_ROW),
                  "Provider": row_with(s, "Provider (Alt-V)")}
        press_ok(s)
    joined = "\n".join(picked)
    assert radio_marked(picked, "Other server (URL)") and not radio_marked(picked, "Local server"), \
        "picking a profile did not move the Backend radio to Other server:\n" + joined
    assert "groq" in fields["Provider"], "the Provider button does not name groq: %r" % fields["Provider"]
    assert endpoint in fields["Endpoint"], "the profile's endpoint is not shown: %r" % fields["Endpoint"]
    assert model in fields["Model"], "the profile's model is not shown: %r" % fields["Model"]
    assert cafile in fields["CA file"], "the profile's CA file is not shown: %r" % fields["CA file"]
    saved = read_xwperc(home)
    assert xwperc_value(saved, "AIBackend") == "1", \
        "Ok did not save the switched-to backend:\n" + saved
    assert xwperc_value(saved, "AIProviderName") == "groq", \
        "Ok did not save the active provider:\n" + saved


def open_advanced(s):
    """Alt-A from the open AI dialog; returns the Advanced dialog's rows."""
    s.key(alt("a"), delay=0.8)
    adv = s.display()
    assert "Advanced AI settings" in "\n".join(adv), \
        "Alt-A did not open the Advanced dialog:\n" + "\n".join(adv)
    return adv


# @scenario SC-ai-options-40
def test_advanced_dialog_shows_fields_and_buttons(tmp_path):
    # Alt-A opens "Advanced AI settings" with its labelled fields (Host command
    # only in a host build), the Fallback explanation, Ok and Cancel.  Each
    # label is asserted in full: the fields start after the longest label, so
    # no label is overwritten by its own field.
    home = str(tmp_path / "home")
    write_xwperc(home, ["AIBackend : 4", "AIPolicy : ask"])
    with session(tmp_path, home) as s:
        open_dialog(s)
        adv = open_advanced(s)
        press_cancel(s)                              # Esc the sub-dialog
        press_cancel(s)                              # Esc the main one
    joined = "\n".join(adv)
    for want in ("Model fallback (Alt-M):", "Edit hook (Alt-H):", "Fallback: a model retried once"):
        assert want in joined, "the Advanced dialog lacks %r:\n%s" % (want, joined)
    host_build = any("Host command" in ln for ln in adv)
    if host_build:
        assert "Host command (Alt-D):" in joined, "the Host command label is incomplete:\n" + joined
    ok_row = next((ln for ln in adv if "Ok" in ln and "Cancel" in ln), "")
    assert ok_row, "Ok and Cancel are not both on one row of the Advanced dialog:\n" + joined


# @scenario SC-ai-options-40
def test_advanced_dialog_shows_both_explanatory_lines(tmp_path):
    # The spec promises two explanatory lines under the fields: one for the
    # fallback model and one for the edit hook.
    home = str(tmp_path / "home")
    write_xwperc(home, ["AIBackend : 4", "AIPolicy : ask"])
    with session(tmp_path, home) as s:
        open_dialog(s)
        adv = open_advanced(s)
        press_cancel(s)
        press_cancel(s)
    joined = "\n".join(adv)
    assert "Fallback: a model retried once" in joined, \
        "the Fallback explanation is missing:\n" + joined
    assert "Edit hook: a command run" in joined, \
        "the Edit hook explanation is missing:\n" + joined
