# /*
#  * Copyright (c) 2026 Yuichi Nakamura (@yunkya2)
#  *
#  * The MIT License (MIT)
#  *
#  * Permission is hereby granted, free of charge, to any person obtaining a copy
#  * of this software and associated documentation files (the "Software"), to deal
#  * in the Software without restriction, including without limitation the rights
#  * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
#  * copies of the Software, and to permit persons to whom the Software is
#  * furnished to do so, subject to the following conditions:
#  *
#  * The above copyright notice and this permission notice shall be included in
#  * all copies or substantial portions of the Software.
#  *
#  * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
#  * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
#  * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
#  * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
#  * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
#  * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
#  * THE SOFTWARE.
#  */

"""Check the actual firmware compiler configurations, not host errno values."""

import json
import pathlib
import shlex
import subprocess
import sys

commands = json.loads(pathlib.Path(sys.argv[1]).read_text())
sources = (
    "/src/net_service.c",
    "/src/net_worker.c",
    "/api/sockets.c",
    "/api/err.c",
    "/libsmb2/lib/socket.c",
)
reference = None
for suffix in sources:
    matches = [entry for entry in commands if entry["file"].endswith(suffix)]
    if len(matches) != 1:
        raise SystemExit(f"Expected one compiler command for {suffix}")
    entry = matches[0]
    arguments = shlex.split(entry["command"])
    preprocess = []
    skip = False
    for argument in arguments:
        if skip:
            skip = False
        elif argument == "-o":
            skip = True
        elif argument != "-c" and argument != entry["file"]:
            preprocess.append(argument)
    preprocess.extend(["-dM", "-E", entry["file"]])
    output = subprocess.run(preprocess, cwd=entry["directory"], check=True,
                            capture_output=True, text=True).stdout
    macros = {}
    for line in output.splitlines():
        if line.startswith("#define "):
            name, _, value = line[8:].partition(" ")
            macros[name] = value
    if "LWIP_PROVIDE_ERRNO" in macros or "errno" not in macros:
        raise SystemExit(f"{suffix}: lwIP must use the C library errno storage")
    values = {name: macros.get(name) for name in (
        "errno", "EINPROGRESS", "EALREADY", "EAGAIN", "ECONNREFUSED",
        "ETIMEDOUT", "ECONNRESET", "EISCONN", "ENOTCONN", "EIO",
    )}
    if reference is None:
        reference = values
    elif values != reference:
        raise SystemExit(f"{suffix}: errno mismatch: {values} != {reference}")
print("Firmware lwIP / service 2 / libsmb2 errno ABI: PASS")
