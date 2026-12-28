<?php
// What the page's script asks for. Every answer is JSON.
require __DIR__ . '/lib.php';
ini_set('display_errors', '0');

function not_updating($id)
{
    $l = lock('update', false);
    if (!$l && (load_file('updating')['id'] ?? '') === $id) throw new Problem('Wait for its firmware update to finish.');
    if ($l) fclose($l);
}

/** The update that's running or was last run, for the page to follow. */
function updating()
{
    $u = load_file('updating');
    if (!isset($u['run'])) return null;
    // it says how it's getting on every few seconds over MQTT; the direct way can't
    $u['lost'] = !$u['done'] && microtime(true) - $u['at'] > ($u['via'] === 'mqtt' ? 75 : 170);
    return $u;
}

/** Runs $job, and if it fails for a monitor that could be managed over MQTT, offers that. */
function or_key($id, $state, callable $job)
{
    try {
        return $job(manage($id, $state));
    } catch (Problem $e) {
        if ($e->kind === 'error' && !($e instanceof MqttProblem) && !isset(own($id)['key'])
            && in_array('settings', (array)($state['commands'] ?? []), true))
            throw new Problem($e->getMessage() . ' It can also be managed over MQTT, if you have its remote key.', 'key');
        throw $e;
    }
}

function answer($do, $post, $q)
{
    $id = $q['id'] ?? null;
    if (!$post) {
        if ($do === 'monitors') {
            $look = look();
            $views = [];
            foreach ($look['monitors'] as $mid => $m) $views[] = view($mid, $m, $look['ok']);
            usort($views, function ($a, $b) {
                return strcasecmp($a['name'], $b['name']) ?: strcmp($a['id'], $b['id']);
            });
            return ['broker' => ['ok' => $look['ok'], 'text' => $look['text']],
                'monitors' => $views, 'file' => load_file('firmware') ?: null, 'updating' => updating()];
        }
        if ($do === 'settings') return or_key($id, known(look(), $id)['state'], function ($way) {
            return $way->read();
        });
        throw new Problem('The dashboard didn\'t understand that.');
    }

    switch ($do) {
        case 'settings':
            $m = known(look(), $id);
            not_updating($id);
            return manage($id, $m['state'])->save(is_array($q['changes'] ?? null) ? $q['changes'] : []);

        case 'test':
            $m = known(look(), $id);
            not_updating($id);
            return ['message' => manage($id, $m['state'])->test_sound()];

        case 'pair':
            $m = known(look(), $id);
            not_updating($id);
            set_own($id, ['key' => (new MonitorPage($id, $m['state']))->pair()]);
            return [];

        case 'monitor':
            known(look(), $id);
            $v = [];
            if (is_string($q['name'] ?? null)) $v['name'] = preg_replace('/^(.{0,40}).*$/us', '$1', trim($q['name']));
            if (is_string($q['host'] ?? null)) {
                $v['host'] = rtrim(preg_replace('/^https?:\/\//', '', trim($q['host'])), '/');
                if ($v['host'] !== '' && !preg_match('/^[A-Za-z0-9]([A-Za-z0-9.-]*[A-Za-z0-9])?(:[0-9]{1,5})?$/D', $v['host']))
                    throw new Problem('That address doesn\'t look right. Use an IP address such as 192.168.88.20.');
            }
            if (!empty($q['forget_password'])) $v['password'] = '';
            elseif (is_string($q['password'] ?? null) && $q['password'] !== '') $v['password'] = $q['password'];
            if (!empty($q['forget_key'])) $v['key'] = '';
            elseif (is_string($q['key'] ?? null) && trim($q['key']) !== '') {
                $v['key'] = preg_replace('/\s+/', '', $q['key']);
                if (!preg_match('/^[\x21-\x7E]{16,64}$/D', $v['key'])) throw new Problem('That doesn\'t look like a remote key. It\'s 32 characters long.');
            }
            set_own($id, $v);
            return [];

        case 'remove':
            $look = look(true);
            if (link_of(known($look, $id), $look['ok']) === 'online')
                throw new Problem('It\'s still online, so it would come straight back. Turn off MQTT on the monitor first.');
            try {
                $mq = new Mqtt();
                $mq->forget("$id/state");
                $mq->forget("$id/status");
                $kept = $mq->collect(["$id/state"]);
                $mq->close();
            } catch (Problem $e) {
                throw new Problem('Not removed: the broker isn\'t connected.');
            }
            if (($kept["$id/state"] ?? '') !== '') throw new Problem('Not removed: the broker doesn\'t let this login delete it.');
            $l = lock('cache');
            $c = load_file('cache');
            unset($c['monitors'][$id]);
            save_file('cache', $c);
            fclose($l);
            set_own($id, ['name' => '', 'host' => '', 'password' => '', 'key' => '']);
            return [];

        case 'reboot':
            not_updating($id);
            $look = look(true);
            $m = known($look, $id);
            if (link_of($m, $look['ok']) !== 'online') throw new Problem('Not rebooted: it isn\'t online.');
            if (!isset($m['state']['commands'])) throw new Problem('Its firmware is too old for this. It needs 1.0.10 or newer.');
            if (!in_array('reboot', (array)$m['state']['commands'], true))
                throw new Problem('It isn\'t set to allow this. Tick "Allow restart over MQTT" on its own page.');
            try {
                $mq = new Mqtt();
                $mq->publish("$id/command", 'reboot');
                $mq->close();
            } catch (Problem $e) {
                throw new Problem('Not rebooted: ' . $e->getMessage());
            }
            return [];

        case 'update':
            $file = load_file('firmware');
            $data = @file_get_contents(DATA_DIR . '/firmware.bin');
            if (!$file || $data === false) throw new Problem('Choose a firmware file first.');
            if (check_firmware($data) != $file || ($q['version'] ?? '') !== $file['version'])
                throw new Problem('The firmware file has changed. Choose it again.');
            $l = lock('update', false);
            if (!$l) throw new Problem('An update is already running.');
            $run = ['id' => $id, 'run' => (string)($q['run'] ?? ''), 'via' => 'direct', 'pct' => null, 'done' => false, 'error' => '', 'at' => microtime(true)];
            save_file('updating', $run);
            try {
                send_firmware($id, $data, $file, $run);
                $run['done'] = true;
            } catch (Problem $e) {
                $run['done'] = true;
                $run['error'] = $e instanceof MqttProblem ? 'The connection to the MQTT broker failed: ' . $e->getMessage() . '.' : $e->getMessage();
                throw $e;
            } finally {
                if (!$run['done']) $run['error'] = 'The dashboard had a problem while sending. The web server\'s error log has the details.';
                $run['done'] = true;
                save_file('updating', ['at' => microtime(true)] + $run);
            }
            return ['via' => $run['via']];
    }
    throw new Problem('The dashboard didn\'t understand that.');
}

function send_firmware($id, $data, $file, array &$run)
{
    $look = look(true);
    $m = known($look, $id);
    if (link_of($m, $look['ok']) !== 'online') throw new Problem('Not updated: it isn\'t online.');
    if ($m['state']['board'] !== $file['board']) throw new Problem('Not updated: that file is for the other kind of board.');
    if (in_array($m['state']['alarm'], ['LOW', 'URGENT LOW'], true))
        throw new Problem('Not updated: it has a low alarm right now, and it can\'t sound alarms while updating.');
    ignore_user_abort(true);             // never stop half way through sending
    set_time_limit(1800);
    $way = manage($id, $m['state'], 'update');
    if ($way instanceof Remote) $run['via'] = 'mqtt';
    else $way->read();                   // right monitor, right password
    $run['at'] = microtime(true);
    save_file('updating', $run);
    $way->upload($data, $file, function ($pct) use (&$run) {
        if (microtime(true) - $run['at'] < 1) return;
        $run['at'] = microtime(true);
        $run['pct'] = $pct;
        save_file('updating', $run);
    });
}

/** The file comes in small pieces, so the web server's upload limit doesn't matter. */
function firmware_piece($q)
{
    $n = (int)($q['piece'] ?? -1);
    $piece = file_get_contents('php://input');
    if (!preg_match('/^[0-9a-f]{16}$/D', (string)($q['upload'] ?? '')) || $n < 0 || $n > 100 || $piece === '')
        throw new Problem('The dashboard didn\'t understand that.');
    $l = lock('update', false);
    if (!$l) throw new Problem('Wait for the update that\'s running to finish.');
    $part = DATA_DIR . '/firmware.part';
    if ($n === 0) save_file('upload', ['id' => $q['upload'], 'next' => 0]);
    if (load_file('upload') !== ['id' => $q['upload'], 'next' => $n]) throw new Problem('The upload was interrupted. Choose the file again.');
    if (file_put_contents($part, $piece, $n ? FILE_APPEND : 0) === false)
        throw new Problem('The dashboard couldn\'t save the file. Check the "data" folder.');
    save_file('upload', ['id' => $q['upload'], 'next' => $n + 1]);
    if (empty($q['last'])) return [];
    try {
        $info = check_firmware(file_get_contents($part));
    } catch (Problem $e) {
        unlink($part);
        throw $e;
    }
    rename($part, DATA_DIR . '/firmware.bin');
    save_file('firmware', $info);
    return [];
}

send_headers();
header('Content-Type: application/json');
$code = 200;
try {
    $post = $_SERVER['REQUEST_METHOD'] === 'POST';
    $do = (string)($_GET['do'] ?? '');
    if (setup_problem() !== '' || !signed_in()) {
        $code = 401;
        $out = ['error' => 'Please reload the page and sign in again.'];
    } elseif ($post && ($_SERVER['HTTP_X_DASHBOARD'] ?? '') !== '1') {
        // other web sites can't add this header, so they can't press our buttons
        $code = 403;
        $out = ['error' => 'Refused: the request came from another web page.'];
    } elseif ($post && $do === 'firmware') {
        $out = firmware_piece($_GET);
    } else {
        $q = $post ? json_decode(file_get_contents('php://input'), true) : $_GET;
        $out = answer($do, $post, is_array($q) ? $q : []);
    }
} catch (Problem $e) {
    $code = 400;
    $out = ['error' => $e instanceof MqttProblem ? 'The connection to the MQTT broker failed: ' . $e->getMessage() . '.' : $e->getMessage(), 'kind' => $e->kind];
} catch (Throwable $e) {
    error_log('Dashboard: ' . $e);
    $code = 500;
    $out = ['error' => 'The dashboard had a problem. The web server\'s error log has the details.'];
}
http_response_code($code);
echo json_encode($out ?: new stdClass(), JSON_INVALID_UTF8_SUBSTITUTE);
