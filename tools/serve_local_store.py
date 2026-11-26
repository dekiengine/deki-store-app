"""Serves a local store (make_local_store.py) like python -m http.server, and
logs how long each file took to send. A device reads at its own pace, so for
a file larger than the network's buffers the time is the device's download
speed.

    python serve_local_store.py <folder>/files [--bind 192.0.2.20] [--port 8000]
"""
import argparse
import functools
import http.server
import sys
import time


class TimedHandler(http.server.SimpleHTTPRequestHandler):
    def copyfile(self, source, outputfile):
        start = time.monotonic()
        sent = 0
        while True:
            block = source.read(64 * 1024)
            if not block:
                break
            outputfile.write(block)
            sent += len(block)
        seconds = time.monotonic() - start
        speed = sent / 1024 / seconds if seconds > 0 else 0
        sys.stderr.write(f'{self.client_address[0]} sent {self.path} {sent} bytes in {seconds:.2f} s, '
                         f'{speed:.0f} KB/s\n')
        sys.stderr.flush()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('folder')
    parser.add_argument('--bind', default='127.0.0.1')
    parser.add_argument('--port', type=int, default=8000)
    args = parser.parse_args()
    handler = functools.partial(TimedHandler, directory=args.folder)
    server = http.server.ThreadingHTTPServer((args.bind, args.port), handler)
    print(f'Serving {args.folder} on http://{args.bind}:{args.port}', flush=True)
    server.serve_forever()


if __name__ == '__main__':
    main()
