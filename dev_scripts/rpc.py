import socket, json, sys

def rpc(cmd, args=None, cmd_id=1, timeout=120):
    payload = {"id": cmd_id, "cmd": cmd}
    if args is not None:
        payload["args"] = args
    s = socket.create_connection(("127.0.0.1", 7654), timeout=timeout)
    s.sendall((json.dumps(payload) + "\n").encode())
    data = b""
    s.settimeout(timeout)
    try:
        while b"\n" not in data:
            chunk = s.recv(65536)
            if not chunk: break
            data += chunk
    finally:
        s.close()
    return json.loads(data.decode().strip())

if __name__ == "__main__":
    r = rpc(sys.argv[1], json.loads(sys.argv[2]) if len(sys.argv) > 2 else None)
    print(json.dumps(r, ensure_ascii=False)[:2000])
