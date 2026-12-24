"""Lane xwpe-openai: the editor's agent against a model server that speaks the OpenAI shape.

The server is the one this machine runs (llama.cpp's, for example); the caller
names it and the runner refuses an address that is not this machine's unless
told otherwise (see ``baseline.py``).  No hosted service is involved.  The
editor reads the server's key, when it needs one, from its own environment
(OPENAI_API_KEY): this lane never reads, prints or stores it.

Nothing here is tuned to make a model pass: the run uses the editor's own
defaults except the backend, the model, the endpoint and the policy.
"""
import os

from lanes import xwpe_common

LANE = "xwpe-openai"
POLICY = "auto"
BACKEND = "openai"
# Set to "native" to measure the server's own calls against the editor's default,
# the TOOL line.  Unset: the editor's own default.
TOOL_FORM_VAR = "XWPE_EVAL_TOOL_FORM"


# The window, in tokens, the editor sizes a task for, when it is to be smaller than the server's own (which the
# runner never changes): a task then folds as it would on a model of that window.  Unset: the server's.
CONTEXT_VAR = "XWPE_EVAL_CONTEXT_TOKENS"


def backend_env(model, endpoint, environ):
    """What the editor is told about the server, from the lane's variables in ``environ``."""
    env = {
        "XWPE_AI_BACKEND": BACKEND,
        "XWPE_AI_MODEL": model,
        "XWPE_AI_ENDPOINT": endpoint,
    }
    form = environ.get(TOOL_FORM_VAR)
    if form:
        env["XWPE_AI_TOOL_FORM"] = form
    window = environ.get(CONTEXT_VAR)
    if window:
        env["XWPE_AI_CONTEXT_TOKENS"] = window
    return env


def run(driver, ctx, model, endpoint):
    """Run the agent on ``ctx`` with ``model`` served at ``endpoint``."""
    server_env = backend_env(model, endpoint, os.environ)
    policy = ctx.session.get("policy", POLICY)
    env = xwpe_common.build_env(ctx.home, ctx.trace_path, policy, server_env)
    return xwpe_common.run_agent(driver, ctx.repo, ctx.home, ctx.trace_path,
                                 env, ctx.deadline_s, ctx.task_text,
                                 ctx.session)
