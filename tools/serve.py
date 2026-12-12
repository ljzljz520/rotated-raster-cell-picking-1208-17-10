#!/usr/bin/env python3
"""Tiny static server for the frontend.

Serves the repository root so /frontend/index.html can fetch ../data/*.json and
../data/*.png. Bind to localhost by default.

Usage: serve.py [port]
"""
import functools
import http.server
import os
import socketserver
import sys

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8000
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

Handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=ROOT)
with socketserver.TCPServer(('127.0.0.1', PORT), Handler) as httpd:
    print(f'serving {ROOT} at http://127.0.0.1:{PORT}/frontend/index.html')
    httpd.serve_forever()
