# SPDX-License-Identifier: Apache-2.0
"""Replay MCP PR #6 with the installed PipeServe client in its wire requests."""

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

MCP_REVISION = "658fc0bb46310b4a6f9ab809d8ae5a9e80a29227"

OPENER = """        self.opener = urllib.request.build_opener(
            urllib.request.ProxyHandler({}),
            urllib.request.HTTPSHandler(context=tls_context),
            RejectRedirects(),
        )"""

CLIENT_CONTEXTS = {
    "adapter_contract.py": 4,
    "inventory_contract.py": 1,
    "mcp_contract.py": 1,
    "modern_contract.py": 1,
}


def replace_exact(text, old, new, count):
    if text.count(old) != count:
        raise ValueError("Pinned MCP transport hook has changed")
    return text.replace(old, new)


def stage(harness, directory):
    revision = subprocess.check_output(["git", "-C", harness, "rev-parse", "HEAD"], text=True).strip()
    if revision != MCP_REVISION:
        raise ValueError("Select the pinned MCP acceptance checkout")
    relative = Path("workflows/acceptance/assets/scripts")
    diff = subprocess.check_output(["git", "-C", harness, "status", "--porcelain", "--", relative])
    if diff:
        raise ValueError("Pinned MCP acceptance scripts have local modifications")

    shutil.copytree(harness / relative, directory)
    shutil.copyfile(Path(__file__).with_name("pipeserve_wire.py"), directory / "pipeserve_wire.py")
    for name, count in CLIENT_CONTEXTS.items():
        path = directory / name
        source = path.read_text(encoding="utf-8")
        source = replace_exact(source, "import ssl\n", "import ssl\nimport pipeserve_wire\n", 1)
        source, replacements = re.subn(
            r"(tls(?:_context)? = )ssl.create_default_context\(cafile=",
            r"\1pipeserve_wire.context(cafile=", source)
        if replacements != count:
            raise ValueError("Pinned MCP certificate context has changed")
        source, replacements = re.subn(
            r"\b(tls(?:_context)?)\.load_cert_chain\((?!root / \"server.crt\")",
            r"pipeserve_wire.load_identity(\1, ", source)
        if replacements != count:
            raise ValueError("Pinned MCP client certificate hook has changed")
        if name == "mcp_contract.py":
            source = replace_exact(source, OPENER, "        self.opener = pipeserve_wire.Opener(tls_context, preview_bounds)", 1)
        if name == "adapter_contract.py":
            call = '            verify_certificate_required(tls_port, str(root / "ca.crt"))'
            source = replace_exact(source, call, call + '''
            pipeserve_wire.require_certificate(origin, root / "ca.crt")''', 1)
            reference = '        baseline = ServiceClient(backend_origin, env["DOCKPIPE_MCP_TOKEN"], None, {}, False, backend_origin)'
            source = replace_exact(source, reference, reference + '''
        baseline.opener = pipeserve_wire.browser_reference_opener()''', 1)
            screenshot = "        verify_browser_screenshot_chunks(client, second, browser[\"id\"], expected, png)"
            source = replace_exact(source, screenshot, screenshot + """
        pipeserve_wire.check_native_png(client, browser["id"], expected, png)""", 1)
        if name == "inventory_contract.py":
            start = source.index("class CatalogServer(")
            end = source.index("def archive_digest(", start)
            source = source[:start] + source[end:]
            start = source.index("    handler = functools.partial(")
            end = source.index("\n\ndef index(", start)
            source = source[:start] + """    with pipeserve_wire.catalog_peer(store, root, filename) as catalog:
        subprocess.run(
            [str(runner), "package", "install", "--remote", catalog, "--kind", "workflow",
             "--name", "dockpipe-mcp", "--sha256", digest],
            cwd=consumer, env={**environment, "SSL_CERT_FILE": str(root / "ca.crt")},
            check=True, timeout=45,
        )
""" + source[end:]
            for unused_import in ("functools", "threading"):
                source = replace_exact(source, f"import {unused_import}\n", "", 1)
            source = replace_exact(source, "from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer\n", "", 1)
            start = source.index("def index(")
            end = source.index("def verify_inventory(", start)
            source = source[:start] + source[end:]
            start = source.index("            descriptors = index(")
            end = source.index("\n\n    missing = ", start)
            source = source[:start] + """            client = fixture.ServiceClient(origin, caller, tls, {}, True, runtime_origin)
            standalone = pipeserve_wire.descriptor_digests(client)
""" + source[end:]
        if name == "mcp_contract.py":
            decode = "            return json.loads(payload), response.headers"
            source = replace_exact(source, decode, """            if label == "tools/list":
                self.discovery_payload = payload
""" + decode, 1)
        path.write_text(source, encoding="utf-8")

    path = directory / "verify.py"
    source = path.read_text(encoding="utf-8")
    source = replace_exact(source, "import adapter_contract as fixture\n",
                           """import adapter_contract as fixture
import pipeserve_wire
import signal


def stop_replay(signum, _frame):
    raise SystemExit(128 + signum)


signal.signal(signal.SIGTERM, stop_replay)
""", 1)
    source = replace_exact(source, "fixture.browser_fixture_page()", "pipeserve_wire.browser_fixture_page()", 1)
    path.write_text(source, encoding="utf-8")


def run_replay(script, environment):
    command = [sys.executable, script]
    with subprocess.Popen(command, env=environment) as replay:
        try:
            status = replay.wait(timeout=300)
        except subprocess.TimeoutExpired:
            replay.terminate()
            try:
                replay.wait(timeout=15)
            except subprocess.TimeoutExpired:
                replay.kill()
                replay.wait()
            raise
        if status:
            raise subprocess.CalledProcessError(status, command)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mcp_checkout", type=Path)
    parser.add_argument("installed_client_request", type=Path)
    parser.add_argument("--native-replay", type=Path, help="also run the ordinary PipeLang replay subsets")
    args = parser.parse_args()
    request = args.installed_client_request.resolve(strict=True)
    catalog = request.with_name("CatalogPeer").resolve(strict=True)
    descriptors = request.with_name("McpDescriptors").resolve(strict=True)
    env = {
        **os.environ,
        "PIPE_SERVE_MCP_REQUEST": str(request),
        "PIPE_SERVE_CATALOG_PEER": str(catalog),
        "PIPE_SERVE_MCP_DESCRIPTORS": str(descriptors),
        "PIPE_SERVE_BROWSER_PEER": str(request.with_name("BrowserPeer")),
    }
    if args.native_replay is not None:
        if not env.get("DOCKPIPE_MCP_TEST_CHROMIUM"):
            parser.error("--native-replay requires a Chromium browser lane")
        env["PIPE_SERVE_NATIVE_MCP_REPLAY"] = str(args.native_replay.resolve(strict=True))
    with tempfile.TemporaryDirectory(prefix="pipeserve-mcp-wire-") as directory:
        scripts = Path(directory) / "scripts"
        stage(args.mcp_checkout.resolve(strict=True), scripts)
        run_replay(scripts / "verify.py", env)


if __name__ == "__main__":
    main()
