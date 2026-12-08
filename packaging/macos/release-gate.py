#!/usr/bin/env python3
"""The release gate in docs/macos.md, unattended, on a disposable Mac such as a
GitHub Actions macOS runner (.github/workflows/mac-release-gate.yml):

  SPEECHER_DISPOSABLE_MACHINE=1 packaging/macos/release-gate.py \\
      SHIPPED.dmg CANDIDATE.dmg CANDIDATE-SIGNATURE.txt EVIDENCE_DIR

It compares the two bundles' signatures (the gate's step 2), installs the
shipped app and gives it what a user would (settings, the TCC grants recorded
against the shipped app's designated requirement, its login item, an OpenAI
key it saves in the Keychain itself), updates it to the candidate with
verify-dmg-update.py, pressing Install and restart through the UI, and then
checks what the new app kept. Each check is a PASS or FAIL line in
EVIDENCE_DIR/summary.txt; what a machine without a person can't check is a
NOT_VERIFIED line, never a pass. The exit status is 1 if any check failed.
"""

import argparse
import contextlib
import importlib.util
import json
import os
import plistlib
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
_spec = importlib.util.spec_from_file_location('verify_dmg_update', HERE / 'verify-dmg-update.py')
update = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(update)

BUNDLE_ID = 'io.github.firemonster612.speecher'
LOG = Path.home() / 'Library/Caches/io.github.firemonster612/speecher/speecher.log'
USER_TCC = Path.home() / 'Library/Application Support/com.apple.TCC/TCC.db'
SYSTEM_TCC = Path('/Library/Application Support/com.apple.TCC/TCC.db')
# Each grant a user may have given the shipped app, in the database macOS keeps
# it in. Automation is recorded per target app: Music, for pausing media.
GRANTS = {
    'kTCCServiceMicrophone': USER_TCC,
    'kTCCServiceAppleEvents': USER_TCC,
    'kTCCServiceAccessibility': SYSTEM_TCC,
    'kTCCServiceListenEvent': SYSTEM_TCC,
    'kTCCServiceScreenCapture': SYSTEM_TCC,
}
AUTOMATION_TARGET = 'com.apple.Music'
DUMMY_OPENAI_KEY = 'sk-release-gate-dummy-0000000000000000'
UPDATE_ATTEMPTS = 3
# QtKeychain's generic password for the OpenAI key (src/core/SecretStore.cpp).
KEYCHAIN_SERVICE, KEYCHAIN_ACCOUNT = 'speecher', 'openai-api-key'
NOT_COVERED = {
    'microphone_audio': 'the runner has no microphone; only the TCC record is checked',
    'shortcut_and_paste': 'dictating with the shortcut into TextEdit needs a person and audio',
    'music_pause_without_prompt': 'needs a dictation while Music plays; only the Automation record is checked',
    'screenshot_refinement_without_prompt': 'needs a refined dictation; only the Screen Recording record is checked',
    'claude_and_codex_sign_in': 'needs real Claude Code and Codex logins in the Keychain',
    'login_starts_speecher': 'needs a log out and back in',
    'launchservices_start_takes_input': 'needs a person to click and type in a window LaunchServices opened',
    'accessibility_off_before_update': 'step 7 needs a second update with the grant removed',
    'setup_assistant_and_first_dictation': 'step 3 needs a person and audio; the gate seeds the settings and grants',
    'no_other_permission_prompt': 'only the Keychain prompt and the Accessibility trust are checked after the update',
}


class Summary:
    def __init__(self, path):
        self.path = path
        self.failed = False
        path.write_text('')

    def record(self, name, verdict, detail=''):
        line = f'{name}={verdict} {detail}'.rstrip()
        print(line, flush=True)
        with open(self.path, 'a') as summary:
            summary.write(line + '\n')
        self.failed |= verdict == 'FAIL'

    def check(self, name, ok, detail=''):
        self.record(name, 'PASS' if ok else 'FAIL', detail)
        return ok


def run(*args):
    """A command's result, whatever its exit status."""
    return update.run(*args, check_status=False)


def sockets():
    """The Unix sockets a Speecher may listen on. The gate's own speecher-*
    work directories sit beside them."""
    return [path for directory in {Path(os.environ.get('TMPDIR', '/tmp')), Path('/tmp')}
            for path in directory.glob('speecher-*') if path.is_socket()]


def ui(evidence, *args):
    """release-gate-ui.js with args, logged to ui.log; whether it matched."""
    started = time.strftime('%H:%M:%S')
    result = run('osascript', '-l', 'JavaScript', HERE / 'release-gate-ui.js', *args)
    with open(evidence / 'ui.log', 'a') as log:
        log.write(f'{started}-{time.strftime("%H:%M:%S")} {args[:2]} -> exit {result.returncode}\n'
                  f'{result.stdout}{result.stderr}\n')
        if result.returncode != 0:
            # Which Speecher processes and sockets there were when it missed.
            processes = run('ps', '-axo', 'pid,ppid,lstart,command').stdout.splitlines()
            log.write(''.join(f'  {line}\n' for line in processes if 'speecher.app' in line)
                      + ''.join(f'  socket {path}\n' for path in sockets()))
    return result.returncode == 0


def app_listening():
    """Whether a Speecher accepts commands on its socket. 0.2.0's `speecher
    status` says idle whether or not one answers, and its `speecher settings`
    starts an app of its own when none does."""
    for path in sockets():
        with socket.socket(socket.AF_UNIX) as client:
            try:
                client.connect(str(path))
                return True
            except OSError:
                continue
    return False


def screenshot(evidence, label):
    run('screencapture', '-x', evidence / f'screen-{label}.png')


@contextlib.contextmanager
def mounted(dmg):
    with tempfile.TemporaryDirectory() as mount:
        update.run('hdiutil', 'attach', dmg, '-readonly', '-nobrowse', '-mountpoint', mount)
        try:
            yield Path(mount) / 'speecher.app'
        finally:
            run('hdiutil', 'detach', mount, '-quiet')


def accessibility_lines(cdhash):
    """trusted= values the app logged at its starts with this cdhash."""
    text = LOG.read_text(errors='replace') if LOG.exists() else ''
    return re.findall(rf'macOS accessibility identity .* trusted=(\d) .*cdhash={cdhash}\b', text)


# --- Step 2: the two bundles' signatures --------------------------------------

def signature(app, evidence, label):
    """codesign's fields and designated requirement for app, kept as evidence."""
    details = run('codesign', '-dv', '--verbose=4', app).stderr
    requirement = run('codesign', '-d', '-r-', app)
    designated = re.search(r'designated => (.*)', requirement.stdout + requirement.stderr)
    (evidence / f'{label}-codesign.txt').write_text(details)
    (evidence / f'{label}-requirement.txt').write_text(requirement.stdout + requirement.stderr)
    fields = dict(line.split('=', 1) for line in details.splitlines() if '=' in line)
    fields['requirement'] = designated[1] if designated else ''
    fields['adhoc'] = 'adhoc' in details
    return fields


def compare_bundles(summary, evidence, shipped_dmg, candidate_dmg):
    with mounted(shipped_dmg) as shipped_app, mounted(candidate_dmg) as candidate_app:
        shipped = signature(shipped_app, evidence, 'shipped')
        candidate = signature(candidate_app, evidence, 'candidate')
        satisfied = run('codesign', '--verify', '-R=' + shipped['requirement'], candidate_app)
        shipped_info = plistlib.loads((shipped_app / 'Contents/Info.plist').read_bytes())
        candidate_info = plistlib.loads((candidate_app / 'Contents/Info.plist').read_bytes())
    (evidence / 'requirement-check.txt').write_text(
        f'codesign --verify -R="{shipped["requirement"]}" candidate/speecher.app\n'
        f'exit {satisfied.returncode}\n{satisfied.stdout}{satisfied.stderr}')

    summary.check('signing.identifier', shipped.get('Identifier') == candidate.get('Identifier') == BUNDLE_ID,
                  f'shipped {shipped.get("Identifier")}, candidate {candidate.get("Identifier")}')
    summary.check('signing.team', shipped.get('TeamIdentifier') == candidate.get('TeamIdentifier'),
                  f'shipped {shipped.get("TeamIdentifier")}, candidate {candidate.get("TeamIdentifier")}')
    summary.check('signing.not_adhoc', not shipped['adhoc'] and not candidate['adhoc'],
                  f'shipped adhoc={shipped["adhoc"]}, candidate adhoc={candidate["adhoc"]}')
    summary.check('signing.shipped_requirement', bool(shipped['requirement']) and satisfied.returncode == 0,
                  f'candidate satisfies: {shipped["requirement"] or "no requirement"}')
    for key in ('SUPublicEDKey', 'CFBundleIdentifier', 'CFBundleExecutable'):
        summary.check(f'plist.{key}', shipped_info.get(key) == candidate_info.get(key),
                      f'shipped {shipped_info.get(key)}, candidate {candidate_info.get(key)}')
    summary.check('plist.CFBundleVersion',
                  int(candidate_info['CFBundleVersion']) > int(shipped_info['CFBundleVersion']),
                  f'shipped {shipped_info["CFBundleVersion"]}, candidate {candidate_info["CFBundleVersion"]}')
    candidate['version'] = candidate_info['CFBundleVersion']
    return shipped, candidate


# --- Step 3: the shipped app as a user set it up -------------------------------

def sql_text(value):
    return "'" + value.replace("'", "''") + "'"


def grant_target(service):
    """The indirect_object_identifier grant() records for service: the target
    app for Automation, which TCC records per target."""
    return AUTOMATION_TARGET if service == 'kTCCServiceAppleEvents' else 'UNUSED'


def tcc_rows(database):
    """Speecher's rows in database, keyed 'service target'."""
    query = ('select service, indirect_object_identifier, auth_value, hex(csreq) from access '
             f'where client = {sql_text(BUNDLE_ID)}')
    rows = run('sudo', 'sqlite3', '-separator', '|', database, query).stdout.splitlines()
    return {f'{service} {target}': (int(value), csreq)
            for service, target, value, csreq in (row.split('|') for row in rows)}


def grant(evidence, requirement):
    """Records each grant against the shipped app's designated requirement, as
    tccd does when a user allows it; returns the compiled requirement in hex."""
    compiled = evidence / 'shipped-requirement.csreq'
    update.run('csreq', '-r=' + requirement, '-b', compiled)
    csreq = compiled.read_bytes().hex().upper()
    for service, database in GRANTS.items():
        update.run('sudo', 'sqlite3', database,
                   'insert or replace into access (service, client, client_type, auth_value, auth_reason, '
                   'auth_version, csreq, indirect_object_identifier_type, indirect_object_identifier, flags, '
                   f'last_modified) values ({sql_text(service)}, {sql_text(BUNDLE_ID)}, 0, 2, 3, 1, '
                   f"X'{csreq}', 0, {sql_text(grant_target(service))}, 0, {int(time.time())})")
    # tccd caches decisions; restart both the system and the user instance.
    run('sudo', 'killall', 'tccd')
    return csreq


def set_up_shipped_app(summary, evidence, shipped_dmg, shipped):
    run('pkill', '-x', 'speecher')
    # Left by an earlier run on a reused Mac, either would pass the checks below
    # without the shipped app having done anything.
    run('security', 'delete-generic-password', '-s', KEYCHAIN_SERVICE, '-a', KEYCHAIN_ACCOUNT)
    LOG.unlink(missing_ok=True)
    for domain in (update.APP_DOMAIN, update.SPARKLE_DOMAIN):
        run('defaults', 'delete', domain)
    shutil.rmtree(update.APP, ignore_errors=True)
    with mounted(shipped_dmg) as app:
        update.run('ditto', app, update.APP)
    work = Path(tempfile.mkdtemp(prefix='speecher-release-gate-'))
    # verify-dmg-update.py's settings: master-0.2.0.conf, with Launch at login
    # on, the OpenAI key read from Speecher's own store, and updates checked
    # every 5 minutes.
    update.seed_settings(work)
    update.run('defaults', 'write', update.SPARKLE_DOMAIN, 'SUEnableAutomaticChecks', '-bool', 'true')
    csreq = grant(evidence, shipped['requirement'])
    (evidence / 'tcc-before.json').write_text(json.dumps({str(db): tcc_rows(db) for db in set(GRANTS.values())}))

    update.run('open', '-a', update.APP)
    try:
        update.wait_for(app_listening, 60, 'the shipped app did not listen')
        trusted = update.wait_for(lambda: accessibility_lines(shipped['CDHash']), 30, 'no accessibility line')
    except TimeoutError as error:
        trusted = []
        summary.record('setup.shipped_app_running', 'FAIL', str(error))
    summary.check('setup.shipped_accessibility', trusted and set(trusted) == {'1'},
                  f'speecher.log trusted={trusted} for the shipped cdhash {shipped["CDHash"]}')

    # Typed into the old app's own field, so the old app writes the Keychain
    # item with its own access list, as it did for its users.
    update.cli('settings')
    time.sleep(3)
    saved = ui(evidence, 'select', 'Accounts')
    time.sleep(2)
    saved = saved and ui(evidence, 'type', 'Enter OpenAI API key', DUMMY_OPENAI_KEY)
    time.sleep(3)
    # Attributes only: without -w, reading them asks for no permission.
    item = run('security', 'find-generic-password', '-s', KEYCHAIN_SERVICE, '-a', KEYCHAIN_ACCOUNT)
    (evidence / 'keychain-item-before.txt').write_text(item.stdout + item.stderr)
    if not saved:
        ui(evidence, 'dump')
    summary.check('setup.openai_key_saved_by_shipped_app', saved and item.returncode == 0,
                  'Accounts > OpenAI API key typed; Keychain item speecher/openai-api-key '
                  + ('present' if item.returncode == 0 else 'missing'))
    screenshot(evidence, 'shipped-setup')

    login = update.login_item()
    (evidence / 'login-item-setup.txt').write_text(login + '\n')
    summary.check('setup.login_item', update.login_item_enabled(login), 'see login-item-setup.txt')
    # Gone before verify-dmg-update.py opens it again: an app still quitting
    # removes the socket the new one just made, leaving it deaf to the CLI.
    update.cli('quit')
    update.wait_for(lambda: not update.speecher_pids(), 60, 'the shipped app did not quit')
    # 0.2.0 checks for updates on its own timer, which App Nap held off for
    # 15 minutes on the runner. Settings opened before that check crashed it
    # (EXC_BAD_ACCESS in SwiftUI), so the gate waits for the timer.
    update.run('defaults', 'write', update.SPARKLE_DOMAIN, 'NSAppSleepDisabled', '-bool', 'true')
    return csreq


# --- Step 4: the update, with Install and restart pressed ----------------------

def crash_reports():
    return set((Path.home() / 'Library/Logs/DiagnosticReports').glob('speecher*'))


def update_once(evidence, out, shipped_dmg, candidate_dmg, signature_file):
    """verify-dmg-update.py into out, pressing Install and restart when the old
    app offers the candidate; its exit status."""
    requests = out / 'https-requests.log'
    with open(out.with_name(out.name + '-output.txt'), 'w') as output:
        script = subprocess.Popen(
            [sys.executable, HERE / 'verify-dmg-update.py', shipped_dmg, candidate_dmg, signature_file, out,
             '--keep-state'],
            stdout=output, stderr=subprocess.STDOUT, env=dict(os.environ, SPEECHER_DISPOSABLE_MACHINE='1'))
        # Pressed again when a minute later still nothing was downloaded.
        pressed_at, dumped = None, False
        while script.poll() is None:
            time.sleep(10)
            served = requests.read_text() if requests.exists() else ''
            if 'GET /appcast-stable.xml' not in served or 'GET /speecher.dmg' in served:
                continue
            if pressed_at is not None and time.monotonic() - pressed_at < 60:
                continue
            if len(update.speecher_pids()) != 1 or not app_listening():
                continue
            update.cli('settings')
            time.sleep(3)
            screenshot(evidence, 'offer')
            # 0.2.0's banner buttons have no accessible title; Install and
            # restart is the first after the offer (UpdateBannerContent).
            if ui(evidence, 'press-after', ' is available'):
                pressed_at = time.monotonic()
            elif not dumped:
                dumped = ui(evidence, 'dump')
        return script.wait()


def run_update(summary, evidence, shipped_dmg, candidate_dmg, signature_file):
    # 0.2.0 crashed now and then on the runner before offering the update
    # (main-thread SwiftUI and CoreGraphics faults); a person would open it
    # again, so the update starts over. The crashes stay in the summary.
    for attempt in range(1, UPDATE_ATTEMPTS + 1):
        out = evidence / f'update-{attempt}'
        crashed_before = crash_reports()
        status = update_once(evidence, out, shipped_dmg, candidate_dmg, signature_file)
        result = (out / 'summary.txt').read_text() if (out / 'summary.txt').exists() else ''
        crashes = crash_reports() - crashed_before
        if status == 0 or 'old.downloaded=PASS' in result or not crashes:
            break
        summary.record(f'update.attempt_{attempt}', 'RETRIED',
                       f'the shipped app crashed before the download: {", ".join(c.name for c in crashes)}')
    for line in result.splitlines():
        name, _, rest = line.partition('=')
        verdict, _, detail = rest.partition(' ')
        summary.record(f'update.{name}', verdict, detail)
    summary.check('update.script', status == 0, f'verify-dmg-update.py exit {status}; see {out.name}-output.txt')
    screenshot(evidence, 'after-update')


# --- Step 5: what the new app kept --------------------------------------------

def check_after_update(summary, evidence, candidate, csreq):
    installed = plistlib.loads((update.APP / 'Contents/Info.plist').read_bytes())['CFBundleVersion']
    if not summary.check('after.candidate_installed', installed == candidate['version'],
                         f'{update.APP} is build {installed}, the candidate {candidate["version"]}'):
        return
    trusted = accessibility_lines(candidate['CDHash'])
    summary.check('after.accessibility_trusted', trusted and set(trusted) == {'1'},
                  f'speecher.log trusted={trusted} for the candidate cdhash {candidate["CDHash"]}')

    with tempfile.NamedTemporaryFile(suffix='.csreq') as compiled:
        compiled.write(bytes.fromhex(csreq))
        compiled.flush()
        requirement = run('csreq', '-r', compiled.name, '-t').stdout.strip()
    satisfied = run('codesign', '--verify', '-R=' + requirement, update.APP).returncode == 0
    rows = {service: tcc_rows(database).get(f'{service} {grant_target(service)}')
            for service, database in GRANTS.items()}
    (evidence / 'tcc-after.json').write_text(json.dumps(rows))
    for service, row in rows.items():
        summary.check(f'after.tcc.{service}', row == (2, csreq) and satisfied,
                      f'record {"allowed" if row and row[0] == 2 else row}, '
                      f'{"unchanged" if row and row[1] == csreq else "changed"}; installed app '
                      f'{"satisfies" if satisfied else "does not satisfy"} its requirement')

    if not update.speecher_pids():
        update.run('open', '-a', update.APP)
        with contextlib.suppress(TimeoutError):
            update.wait_for(update.speecher_pids, 60, 'the new app did not start')
    # The new app reads the saved keys when the ChatGPT panel on Models first
    # opens and gives up on a Keychain read after 1.5 s, as it does on a prompt
    # nobody answers; the OpenAI API key field reads "Saved" only when the read
    # succeeded. It is the first text field after the row labelled ChatGPT API
    # key; other secrets, such as the CLI Proxy API key, read "Saved" too.
    # Pressing Models in the sidebar also closes the Settings dialog, which
    # opens on What's new after an update.
    update.cli('settings')
    time.sleep(3)
    opened = ui(evidence, 'press', 'Models')
    time.sleep(2)
    opened = opened and ui(evidence, 'press', 'ChatGPT')
    time.sleep(5)
    saved = opened and ui(evidence, 'field-after', 'ChatGPT API key', 'Saved')
    inspected = run('osascript', '-e', 'tell application "System Events" to if exists process "SecurityAgent" '
                    'then return count windows of process "SecurityAgent"')
    prompt = inspected.stdout.strip()
    # A failed inspection proves nothing, so it fails the check.
    no_prompt = inspected.returncode == 0 and prompt in ('', '0')
    screenshot(evidence, 'key-check')
    if not saved:
        ui(evidence, 'dump')
    asked = ''
    if prompt not in ('', '0'):
        # What the Keychain dialog says: which app asks for which item.
        asked = run('osascript', '-e', 'tell application "System Events" to get value of static texts '
                    'of windows of process "SecurityAgent"').stdout.strip()
        (evidence / 'keychain-prompt.txt').write_text(asked + '\n')
    windows = (f'SecurityAgent windows {prompt or 0}' if inspected.returncode == 0
               else f'SecurityAgent not inspected: {inspected.stderr.strip()}')
    summary.check('after.openai_key_without_prompt', saved and no_prompt,
                  f'Models › ChatGPT panel {"opened" if opened else "not found"}; OpenAI API key field '
                  f'{"reads Saved" if saved else "does not read Saved"}; {windows}'
                  + (f'; it says: {asked}' if asked else ''))

    # The shipped app had no History, so these lines are the candidate's: it
    # opened History through the bundled SQLite driver, with trigram search.
    log = LOG.read_text(errors='replace') if LOG.exists() else ''
    opened = re.findall(r'history store (?:opened|could not open)[^\n]*', log)
    summary.check('after.history_opens', any('search=trigram' in line for line in opened),
                  '; '.join(opened[-2:]) or 'speecher.log says nothing about History')

    login = update.login_item()
    (evidence / 'login-item-after-gate.txt').write_text(login + '\n')
    apps = [block for block in re.split(r'\n\s*\n', login) if re.search(r'Type:\s*app', block)]
    summary.check('after.login_item_once', len(apps) == 1 and update.login_item_enabled(login),
                  f'{len(apps)} app entries; see login-item-after-gate.txt')


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('shipped', type=Path)
    parser.add_argument('candidate', type=Path)
    parser.add_argument('signature', type=Path)
    parser.add_argument('evidence', type=Path)
    options = parser.parse_args()
    if os.environ.get('SPEECHER_DISPOSABLE_MACHINE') != '1':
        sys.exit('This replaces Speecher, its settings and TCC records and trusts a throwaway CA; '
                 'set SPEECHER_DISPOSABLE_MACHINE=1 on a throwaway Mac.')
    evidence = options.evidence.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    summary = Summary(evidence / 'summary.txt')
    shipped_dmg, candidate_dmg = options.shipped.resolve(), options.candidate.resolve()

    shipped, candidate = compare_bundles(summary, evidence, shipped_dmg, candidate_dmg)
    csreq = set_up_shipped_app(summary, evidence, shipped_dmg, shipped)
    run_update(summary, evidence, shipped_dmg, candidate_dmg, options.signature.resolve())
    check_after_update(summary, evidence, candidate, csreq)
    for name, reason in NOT_COVERED.items():
        summary.record(f'manual.{name}', 'NOT_VERIFIED', reason)
    if LOG.exists():
        shutil.copyfile(LOG, evidence / 'speecher.log')
    crashed = {'shipped': [], 'candidate': []}
    for report in sorted(crash_reports()):
        shutil.copyfile(report, evidence / report.name)
        build = json.loads(report.read_text().split('\n', 1)[0]).get('build_version')
        crashed['candidate' if build == candidate['version'] else 'shipped'].append(report.name)
    summary.check('crashes.candidate', not crashed['candidate'], ', '.join(crashed['candidate']))
    if crashed['shipped']:
        summary.record('crashes.shipped', 'NOTED', ', '.join(crashed['shipped']))
    unified = run('log', 'show', '--last', '60m', '--style', 'compact', '--predicate', 'process == "speecher"')
    (evidence / 'unified.log').write_text(unified.stdout + unified.stderr)
    summary.record('gate', 'FAIL' if summary.failed else 'PASS')
    return 1 if summary.failed else 0


if __name__ == '__main__':
    sys.exit(main())
