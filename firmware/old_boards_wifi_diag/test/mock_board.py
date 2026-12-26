"""Stand-in for the board, for trying the dashboard with no hardware.
Usage: python mock_board.py sample.json [port]   then connect the dashboard to 127.0.0.1:<port>"""
import http.server, sys

body = open(sys.argv[1], "rb").read()
port = int(sys.argv[2]) if len(sys.argv) > 2 else 8765

class H(http.server.BaseHTTPRequestHandler):
    def _send(self, data):
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)
    def do_GET(self):
        self._send(body)
    def do_POST(self):
        self._send(b'{"ok":true}')
    def log_message(self, *a):
        pass

http.server.HTTPServer(("127.0.0.1", port), H).serve_forever()
