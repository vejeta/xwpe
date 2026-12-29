"""A key typed in the AI settings dialog must not vanish when the active
provider is switched with the Provider picker (Alt-V), and is written only
when the dialog is confirmed.

Each OpenAI-compatible provider keeps its own key file
(~/.config/xwpe/openai-api-key-<name>).  Switching providers reloads the key
field from the picked provider's file, so a key that was typed but not yet
confirmed with Ok used to be clobbered and appear lost.  The dialog holds it
for the provider it was typed under: Ok writes it to that provider's file,
Cancel leaves everything as it was.  Each row types a key while provider
"prova" is active, switches to "provb", and leaves the dialog one way.
"""
import os


from build_config import requires
from wpe_driver import WpeSession

pytestmark = requires("enable-ai")

SECRET = "sk-prova-SECRET-123"


def _read_key_file(cfg, provider):
    path = os.path.join(cfg, "openai-api-key-" + provider)
    if not os.path.exists(path):
        return None
    with open(path) as fh:
        return fh.read().split("\n")[0].strip()      # line 2 names the server


def _type_switch_and_leave(tmp_path, leave):
    """Type a key under prova, switch to provb and press @leave; returns the config folder."""
    home = str(tmp_path / "home")
    cfg = os.path.join(home, ".config", "xwpe")
    os.makedirs(cfg)
    with open(os.path.join(cfg, "xwperc"), "w") as fh:
        fh.write(
            "[Programming]\n"
            "AIBackend : 1\n"                       # OpenAI-compatible
            "AIProviderName : prova\n"
            "AIProvider : prova|http://127.0.0.1:1111/v1|m|\n"
            "AIProvider : provb|http://127.0.0.1:2222/v1|m|\n"
        )
    # No OPENAI_API_KEY: the env var shadows the per-provider key files.
    env = {"XWPE_AI_ENABLE": "1", "HOME": home, "OPENAI_API_KEY": ""}

    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(env)) as s:
        s.key("\033o", delay=0.5); s.key("i", delay=0.6)   # Options > AI
        s.key("\033k", delay=0.4)                          # focus API key field
        for ch in SECRET:
            s.key(ch, delay=0.02)
        s.key("\033v", delay=0.6)                          # Alt-V -> provider picker
        s.key("\033[B", delay=0.35)                        # Down: prova -> provb
        s.key("\r", delay=0.6)                             # select provb
        s.key(leave, delay=0.8)
    return cfg


# @scenario SC-ai-options-39
def test_typed_key_survives_provider_switch(tmp_path):
    cfg = _type_switch_and_leave(tmp_path, "\033o")        # Ok
    saved = _read_key_file(cfg, "prova")
    assert saved == SECRET, (
        "the key typed for provider 'prova' was lost when switching to "
        "'provb'; openai-api-key-prova = %r" % saved)
    assert _read_key_file(cfg, "provb") is None


# @scenario SC-ai-options-39
def test_typed_key_is_not_written_when_the_dialog_is_cancelled(tmp_path):
    cfg = _type_switch_and_leave(tmp_path, "\033")         # Esc
    written = sorted(name for name in os.listdir(cfg) if "api-key" in name)
    assert written == [], written
