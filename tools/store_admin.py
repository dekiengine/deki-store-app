#!/usr/bin/env python3
"""The Store Admin app's helper: each run does one thing and prints one JSON
object, which the app shows. It does no work of its own: it runs
store_review.py's and publish_store.py's, so the commands and the app do
exactly the same.

    python store_admin.py --workspace C:/store-review <what> [...]

    status                     the catalog online and on this computer
    waiting                    the uploads waiting for review, each checked
                               (fetched and looked inside, as `fetch` does),
                               and those approved but not published yet
    reject <upload id> --reason <why>
    remove <app id> --reason <why>
                               take a published app out of the catalog (it
                               goes when you next publish)
    prepare                    take in what was approved, sign and check:
                               what publishing would change
    push-store --expect <sha256>
    live                       the catalog number the store serves now
    build-website --expect <sha256>
                               start the website build that shows the
                               catalog, once the store serves it

Approving is not here: it needs the owner's passkey, which only the admin
page (admin.dekiengine.com) in a browser can ask for. `prepare` then checks
that passkey's signature of each approval, as `publish` always does.

Each step after `prepare` checks the catalog again and that it is still the
one the owner saw (--expect, its SHA-256). Every answer has "ok", and on
failure "error", in words for the owner; "log" is what the tools wrote.
Lists of words are lists of {"text": ...}.
"""

import argparse
import io
import json
import os
import sys
import urllib.parse

import publish_store as publish
import store_review as review


def texts(items):
    return [{'text': str(item)} for item in items]


def plan_answer(plan):
    if plan is None:
        return {'plan': None}
    shown = dict(plan)
    for key in ('added', 'updated', 'removed'):
        shown[key] = texts(plan[key])
    return {'plan': shown}


def status(workspace, live_sequence):
    catalog = workspace.catalog()
    signed = os.path.exists(workspace.catalog_path() + '.sig')
    apps = [{'id': a.get('id', ''), 'name': a.get('name', ''), 'version': a.get('version', ''),
             'developer': a.get('developer', ''), 'category': a.get('category', '')}
            for a in catalog.get('apps', [])]
    return {'live': live_sequence(), 'sequence': int(catalog.get('sequence', 0)),
            'hasCatalog': os.path.exists(workspace.catalog_path()), 'signed': signed, 'apps': apps}


def waiting(workspace, cloudflare, log):
    uploads = []
    for item in review.waiting_uploads(workspace, cloudflare):
        row = item['row']
        upload_id = str(row.get('id'))
        errors, warnings = list(item['wrong']), []
        if not errors:
            report_path = os.path.join(workspace.upload_folder(upload_id), 'report.json')
            report = review.load_json(report_path, None) if item['fetched'] else None
            if report is None or report.get('upload', {}).get('sha256') != row.get('sha256'):
                try:
                    review.command_fetch(workspace, cloudflare, upload_id, log)
                    report = review.load_json(report_path, None)
                except review.ReviewError as error:
                    report = {'errors': [str(error)], 'warnings': []}
            errors += report.get('errors', [])
            warnings += report.get('warnings', [])
        uploads.append({'id': upload_id, 'appId': row.get('app_id', ''), 'name': row.get('name', ''),
                        'version': row.get('version', ''), 'target': row.get('target', ''),
                        'developer': row.get('login', ''), 'summary': row.get('summary', ''),
                        'category': row.get('category', ''), 'errors': texts(errors), 'warnings': texts(warnings)})
    rows, _ = cloudflare.query(
        "SELECT u.id, u.app_id, u.name, u.version, u.target, d.login FROM uploads u "
        "JOIN developers d ON d.id = u.developer_id "
        "WHERE u.status = 'approved' AND u.published_at IS NULL ORDER BY u.decided_at LIMIT 100")
    approved = [{'id': str(r.get('id')), 'appId': r.get('app_id', ''), 'name': r.get('name', ''),
                 'version': r.get('version', ''), 'target': r.get('target', ''), 'developer': r.get('login', '')}
                for r in rows]
    return {'uploads': uploads, 'approved': approved}


def run(args, out, log, base=review.API_BASE, live_sequence=publish.fetch_live_sequence, trusted=None,
        start_build=publish.start_site_build):
    workspace = review.Workspace(args.workspace)

    def cloudflare():
        return review.Cloudflare(workspace.settings, os.environ.get('CLOUDFLARE_API_TOKEN', ''), base)

    def publisher():
        key, sign_command = publish.settings_for(workspace, args.key, args.store_sign)
        made = publish.Publisher(workspace, sign_command=sign_command, key_path=key,
                                 trusted=trusted if trusted is not None else publish.app_keys(), out=log,
                                 live_sequence=live_sequence, start_build=start_build)
        made.ready()
        return made

    def checked():
        """The plan again, checked, and still the one the owner saw."""
        made = publisher()
        plan = made.check()
        if plan is None or plan['catalogSha256'] != args.expect:
            raise publish.Stop('the catalog changed since it was shown to you. Nothing was pushed: '
                               'press Publish again to see it as it is now.')
        return made, plan

    if args.what == 'status':
        return status(workspace, live_sequence)
    if args.what == 'live':
        return {'live': live_sequence()}
    if args.what == 'waiting':
        return waiting(workspace, cloudflare(), log)
    if args.what == 'reject':
        review.command_reject(workspace, cloudflare(), args.subject, args.reason, log)
        return {}
    if args.what == 'remove':
        review.command_pull(workspace, args.subject, args.reason, log)
        return {}
    if args.what == 'prepare':
        cloud = cloudflare()
        made = publisher()
        return plan_answer(made.prepare(lambda text: review.command_publish(workspace, cloud, text)))
    if args.what == 'push-store':
        made, plan = checked()
        made.push_store(plan)
        return plan_answer(plan)
    if args.what == 'build-website':
        made, plan = checked()
        return {'started': made.build_website(plan)}
    raise publish.Stop(f'unknown request {args.what}')


def parser():
    made = argparse.ArgumentParser(description='The Store Admin app\'s helper: one request, one JSON answer.')
    made.add_argument('--workspace', default=os.environ.get('DEKI_STORE_REVIEW', 'store-review'))
    made.add_argument('--key')
    made.add_argument('--store-sign')
    # Only for trying the app against a stand-in for Cloudflare on this
    # computer: the token is never sent anywhere else.
    made.add_argument('--api-base', default=review.API_BASE)
    made.add_argument('--live-url', default=publish.LIVE_CATALOG)
    made.add_argument('--expect', default='')
    made.add_argument('--reason', default='')
    made.add_argument('what', choices=['status', 'waiting', 'reject', 'remove', 'prepare', 'push-store', 'live',
                                       'build-website'])
    made.add_argument('subject', nargs='?', default='')
    return made


def main(argv=None, out=sys.stdout, **hooks):
    args = parser().parse_args(argv)
    log = io.StringIO()
    try:
        if args.api_base != review.API_BASE:
            host = urllib.parse.urlparse(args.api_base).hostname
            if host not in ('127.0.0.1', 'localhost'):
                raise publish.Stop('--api-base is only for a stand-in on this computer')
            hooks.setdefault('base', args.api_base)
        if args.live_url != publish.LIVE_CATALOG:
            if urllib.parse.urlparse(args.live_url).hostname not in ('127.0.0.1', 'localhost'):
                raise publish.Stop('--live-url is only for a stand-in on this computer')
            hooks.setdefault('live_sequence', lambda: publish.fetch_live_sequence(args.live_url))
            # A stand-in store is never shown on the real website.
            hooks.setdefault('start_build', lambda: False)
        answer = dict(run(args, out, log, **hooks), ok=True)
    except (publish.Stop, review.ReviewError) as error:
        answer = {'ok': False, 'error': str(error)}
    except Exception as error:
        answer = {'ok': False, 'error': f'something unexpected went wrong: {type(error).__name__}: {error}'}
    answer['log'] = log.getvalue()
    out.write(json.dumps(answer, ensure_ascii=True) + '\n')
    return 0 if answer['ok'] else 1


if __name__ == '__main__':
    sys.exit(main())
