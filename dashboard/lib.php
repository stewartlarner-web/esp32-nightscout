<?php
// Nightscout Monitor dashboard: everything behind the web page.
// It reads each monitor's state from the MQTT broker, and changes settings or
// updates firmware through the monitor's own settings page. The monitors never
// take orders from MQTT. Needs PHP 7.4 or newer and no extensions. See README.md.

const DATA_DIR = __DIR__ . '/data';
const STALE_MINUTES = 15;        // same as STALE_MINUTES in the sketch
const QUIET_SECONDS = 180;       // online monitors send every minute; flag one that has stopped
const CACHE_SECONDS = 2;         // several open pages share one look at the broker
const SCAN_SECONDS = 60;         // how often to look for monitors with a topic of their own
const LOGIN_DAYS = 30;
const MAX_FIRMWARE = 0x1E0000;   // app partition size with "Minimal SPIFFS"
const CHIPS = [0 => 'ESP32-32E', 9 => 'ESP32-S3-Touch-LCD-2.8'];   // chip id in the file => "board" in the MQTT data
const ALARMS = ['URGENT LOW' => 'Urgent low', 'LOW' => 'Low', 'HIGH' => 'High', 'URGENT HIGH' => 'Urgent high', 'NO DATA' => 'No data'];
const TEXT_FIELDS = ['url', 'secret', 'units', 'ulow', 'low', 'high', 'uhigh', 'nstart', 'nend', 'bday', 'bnight'];
const TICK_FIELDS = ['sound', 'flip', 'invert'];

/** Something to tell the user. kind "password" asks for the monitor's password. */
class Problem extends Exception
{
    public $kind;
    public function __construct($text, $kind = 'error')
    {
        parent::__construct($text);
        $this->kind = $kind;
    }
}

// ---------------------------------------------------------------------------
//  Configuration and saved data
// ---------------------------------------------------------------------------
function config()
{
    static $c = null;
    if ($c === null) {
        // use an edited file straight away, even if PHP has the old one in its cache
        if (function_exists('opcache_invalidate')) @opcache_invalidate(__DIR__ . '/config.php');
        $c = require __DIR__ . '/config.php';
    }
    return $c;
}

/** What still has to be done before the page can work, or ''. */
function setup_problem()
{
    $c = config();
    if (!is_array($c) || strlen((string)($c['page_password'] ?? '')) < 8)
        return 'Open config.php in a text editor and choose a page password of 8 characters or more.';
    if (trim((string)($c['mqtt_host'] ?? '')) === '') return 'Open config.php in a text editor and enter your MQTT broker\'s address.';
    if (!is_dir(DATA_DIR) || !is_writable(DATA_DIR))
        return 'The web server can\'t save in the "data" folder. On Linux, run: sudo chown www-data ' . DATA_DIR;
    return '';
}

// Saved files start with this line, so opening one in a browser shows nothing.
const GUARD = "<?php exit; ?>\n";

function load_file($name)
{
    $text = @file_get_contents(DATA_DIR . "/$name.php");
    $data = $text === false ? null : json_decode(substr($text, strlen(GUARD)), true);
    return is_array($data) ? $data : [];
}

function save_file($name, array $data)
{
    $path = DATA_DIR . "/$name.php";
    $tmp = $path . '.' . bin2hex(random_bytes(4)) . '.php';
    $ok = touch($tmp) && chmod($tmp, 0600)
        && file_put_contents($tmp, GUARD . json_encode($data, JSON_PRETTY_PRINT | JSON_INVALID_UTF8_SUBSTITUTE)) !== false
        && rename($tmp, $path);
    if (!$ok) throw new Problem('The dashboard couldn\'t save. Check the "data" folder.');
}

/** Holds a lock until the returned handle is closed or the request ends. Null if it's taken and we shouldn't wait. */
function lock($name, $wait = true)
{
    $f = fopen(DATA_DIR . "/$name.lock", 'c');
    if (!$f) throw new Problem('The dashboard couldn\'t save. Check the "data" folder.');
    return flock($f, $wait ? LOCK_EX : LOCK_EX | LOCK_NB) ? $f : null;
}

/** What the user entered for one monitor: name, host, password. */
function own($id)
{
    return load_file('monitors')[$id] ?? [];
}

function set_own($id, array $values)
{
    $l = lock('monitors');
    $all = load_file('monitors');
    $all[$id] = array_filter(array_merge($all[$id] ?? [], $values), 'strlen');
    if (!$all[$id]) unset($all[$id]);
    save_file('monitors', $all);
    fclose($l);
}

// ---------------------------------------------------------------------------
//  Signing in
// ---------------------------------------------------------------------------
function login_sign($expires)
{
    $l = lock('login');
    $s = load_file('login');
    if (empty($s['key'])) {
        $s['key'] = bin2hex(random_bytes(32));
        save_file('login', $s);
    }
    fclose($l);
    // the password is part of it, so changing the password signs everyone out
    return hash_hmac('sha256', (string)$expires, $s['key'] . config()['page_password']);
}

function signed_in()
{
    $c = $_COOKIE['ns_login'] ?? '';
    return is_string($c) && preg_match('/^([0-9]{1,12})\.([0-9a-f]{64})$/', $c, $m) && (int)$m[1] > time()
        && hash_equals(login_sign($m[1]), $m[2]);
}

function sign_in($password)
{
    $l = lock('guess');                         // one guess at a time, and slowly
    $ok = hash_equals(hash('sha256', (string)config()['page_password']), hash('sha256', $password));
    if (!$ok) sleep(1);
    fclose($l);
    if (!$ok) return false;
    $expires = time() + LOGIN_DAYS * 86400;
    setcookie('ns_login', $expires . '.' . login_sign($expires), [
        'expires' => $expires, 'path' => '', 'httponly' => true, 'samesite' => 'Strict',
        'secure' => !empty($_SERVER['HTTPS']) && $_SERVER['HTTPS'] !== 'off']);
    return true;
}

function send_headers()
{
    header('Cache-Control: no-store');
    header('X-Content-Type-Options: nosniff');
    header('X-Frame-Options: DENY');
    header("Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
        . "connect-src 'self'; base-uri 'none'; form-action 'self'");
}

// ---------------------------------------------------------------------------
//  Small MQTT 3.1.1 client. PHP only runs while a page is asking for something,
//  so it connects, collects the messages the broker has kept, and leaves.
// ---------------------------------------------------------------------------
class Mqtt
{
    private $s;
    private $until;

    private static function str($s)
    {
        return pack('n', strlen($s)) . $s;
    }

    private function send($first, $body = '')
    {
        $n = strlen($body);
        $len = '';
        do {
            $b = $n & 0x7F;
            $n >>= 7;
            $len .= chr($b | ($n ? 0x80 : 0));
        } while ($n);
        $out = chr($first) . $len . $body;
        while ($out !== '') {
            $w = @fwrite($this->s, $out);
            if (!$w) throw new Problem('connection lost');
            $out = (string)substr($out, $w);
        }
    }

    private function exact($n)
    {
        $buf = '';
        while (strlen($buf) < $n) {
            $left = $this->until - microtime(true);
            if ($left <= 0) throw new Problem('the broker is too slow to answer');
            stream_set_timeout($this->s, (int)$left, (int)(($left - (int)$left) * 1e6));
            $part = fread($this->s, min(65536, $n - strlen($buf)));
            if ($part === false || $part === '') {
                if (stream_get_meta_data($this->s)['timed_out']) continue;
                throw new Problem('connection lost');
            }
            $buf .= $part;
        }
        return $buf;
    }

    private function packet()
    {
        $first = ord($this->exact(1));
        $n = $shift = 0;
        do {
            if ($shift > 21) throw new Problem('the server\'s reply isn\'t MQTT');
            $b = ord($this->exact(1));
            $n |= ($b & 0x7F) << $shift;
            $shift += 7;
        } while ($b & 0x80);
        if ($n > 1 << 20) {                      // someone else's big message: read past it
            for (; $n > 0; $n -= 65536) $this->exact(min($n, 65536));
            return [0, ''];
        }
        return [$first, $n ? $this->exact($n) : ''];
    }

    public function __construct($seconds = 8)
    {
        $c = config();
        $host = trim($c['mqtt_host']);
        $port = (int)$c['mqtt_port'];
        $this->until = microtime(true) + $seconds;
        if (!filter_var($host, FILTER_VALIDATE_IP) && gethostbyname($host) === $host) throw new Problem("can't find $host");
        $this->s = @stream_socket_client("tcp://$host:$port", $no, $why, 4);
        if (!$this->s) throw new Problem("no answer from $host:$port");
        $user = (string)$c['mqtt_user'];
        $pass = (string)$c['mqtt_password'];
        $flags = 0x02 | ($user !== '' ? 0x80 : 0) | ($user !== '' && $pass !== '' ? 0x40 : 0);
        $this->send(0x10, self::str('MQTT') . chr(4) . chr($flags) . pack('n', 30) . self::str('nsdash-' . bin2hex(random_bytes(5)))
            . ($flags & 0x80 ? self::str($user) : '') . ($flags & 0x40 ? self::str($pass) : ''));
        list($first, $ack) = $this->packet();
        if ($first !== 0x20 || strlen($ack) !== 2) throw new Problem('the server\'s reply isn\'t MQTT');
        if ($ack[1] === "\x04" || $ack[1] === "\x05") throw new Problem('the broker refused the user name or password');
        if ($ack[1] !== "\0") throw new Problem('the broker refused the connection');
    }

    /** topic => message, for everything the broker has kept on these topics */
    public function collect(array $topics)
    {
        $body = "\x00\x01";
        foreach ($topics as $t) $body .= self::str($t) . "\0";
        $this->send(0x82, $body);
        $this->send(0xC0);                       // the reply to this ping comes after the kept messages
        $got = [];
        $end = null;
        while (true) {
            if ($end !== null) {                 // some brokers send a few late, so wait a moment for them
                $r = [$this->s];
                $w = $e = null;
                $left = $end - microtime(true);
                if ($left <= 0) break;
                if (!stream_get_meta_data($this->s)['unread_bytes'] && !stream_select($r, $w, $e, 0, (int)($left * 1e6))) break;
            }
            list($first, $body) = $this->packet();
            if ($first >> 4 === 13) {
                $end = microtime(true) + 0.2;
            } elseif ($first >> 4 === 9) {
                if (strspn($body, "\x80", 2) === strlen($body) - 2) throw new Problem('the broker doesn\'t let this user read the topics');
            } elseif ($first >> 4 === 3 && strlen($body) >= 2) {
                $n = unpack('n', $body)[1];
                $got[substr($body, 2, $n)] = (string)substr($body, 2 + $n + ($first & 0x06 ? 2 : 0));
            }
        }
        return $got;
    }

    public function forget($topic)
    {
        $this->send(0x31, self::str($topic));    // an empty kept message = the broker forgets it
    }

    public function close()
    {
        $this->send(0xE0);
        fclose($this->s);
    }
}

// ---------------------------------------------------------------------------
//  What the monitors have told us
// ---------------------------------------------------------------------------
function is_num($v)
{
    return is_int($v) || is_float($v);
}

/** The state message if it's from this sketch, or null. Other devices use /state topics too. */
function read_state($text)
{
    $s = json_decode($text, true);
    if (!is_array($s) || !is_num($s['uptime_s'] ?? null) || !is_bool($s['muted'] ?? null)) return null;
    foreach (['version', 'board', 'alarm'] as $k) if (!is_string($s[$k] ?? null)) return null;
    return $s;
}

/** Everything known about the monitors, asking the broker if the last look is too old. */
function look($fresh = false)
{
    $l = lock('cache');
    $c = load_file('cache') + ['at' => 0, 'scan' => 0, 'ok' => false, 'text' => '', 'monitors' => []];
    $now = microtime(true);
    if (!$fresh && $now - $c['at'] < CACHE_SECONDS && $c['at'] <= $now) return $c;
    $scan = $now - $c['scan'] > SCAN_SECONDS || $c['scan'] > $now;
    try {
        // "#" also finds monitors with a topic of their own, but on a busy broker it's a lot to read, so not every time
        $topics = ['nightscout-monitor/+/state', 'nightscout-monitor/+/status'];
        if ($scan) $topics[] = '#';
        foreach ($c['monitors'] as $id => $m) array_push($topics, "$id/state", "$id/status");
        $q = new Mqtt();
        $got = $q->collect($topics);
        $q->close();
        $now = microtime(true);
        foreach ($got as $topic => $text) {
            $topic = (string)$topic;
            if (strlen($topic) < 7 || substr($topic, -6) !== '/state' || !($s = read_state($text))) continue;
            $id = substr($topic, 0, -6);
            $old = $c['monitors'][$id] ?? null;
            // The message doesn't say when it was sent, so work it out: start time plus time running.
            // Before the monitor knows the time, use when we first saw this message instead.
            $sent = null;
            if (is_num($s['started_at'] ?? null)) $sent = min($now, $s['started_at'] + $s['uptime_s']);
            elseif ($old) $sent = $old['state'] === $s ? $old['sent'] : $now;
            $c['monitors'][$id] = ['state' => $s, 'sent' => $sent];
        }
        foreach ($c['monitors'] as $id => $m) $c['monitors'][$id]['status'] = $got["$id/status"] ?? '';
        $c['ok'] = true;
        $c['text'] = 'connected';
        if ($scan) $c['scan'] = $now;
    } catch (Problem $e) {
        $c['ok'] = false;
        $c['text'] = $e->getMessage();
    }
    $c['at'] = microtime(true);
    save_file('cache', $c);
    fclose($l);
    return $c;
}

function known($look, $id)
{
    if (!is_string($id) || !isset($look['monitors'][$id])) throw new Problem('That monitor isn\'t on the list any more.');
    return $look['monitors'][$id];
}

function name_of($id)
{
    $id = (string)$id;
    $slash = strrpos($id, '/');
    return own($id)['name'] ?? ($slash === false ? $id : substr($id, $slash + 1));
}

/** Where the monitor's settings page is, or null. */
function address_of($id, $state)
{
    $own = own($id)['host'] ?? '';
    if ($own !== '') return $own;
    $ip = $state['ip'] ?? null;
    // the page's password goes to this address, so only ones on a home network or VPN
    return is_string($ip) && filter_var($ip, FILTER_VALIDATE_IP, FILTER_FLAG_IPV4)
        && !filter_var($ip, FILTER_VALIDATE_IP, FILTER_FLAG_IPV4 | FILTER_FLAG_NO_PRIV_RANGE) ? $ip : null;
}

function ago($seconds)
{
    $m = (int)($seconds / 60);
    if ($m < 1) return 'just now';
    if ($m < 60) return "$m min ago";
    if ($m < 48 * 60) return intdiv($m, 60) . ' h ' . $m % 60 . ' min ago';
    return intdiv($m, 1440) . ' days ago';
}

function link_of($m, $broker_ok)
{
    if ($m['status'] === 'offline') return 'offline';
    $silent = $m['sent'] === null ? null : microtime(true) - $m['sent'];
    return $broker_ok && $m['status'] === 'online' && $silent !== null && $silent <= QUIET_SECONDS ? 'online' : 'quiet';
}

function view($id, $m, $broker_ok)
{
    $id = (string)$id;
    $s = $m['state'];
    $now = microtime(true);
    $silent = $m['sent'] === null ? null : $now - $m['sent'];
    $link = link_of($m, $broker_ok);

    $age = null;
    if (!empty($s['reading_time']) && is_num($s['reading_time'])) $age = max(0, $now - $s['reading_time']);
    elseif (is_num($s['reading_age_min'] ?? null) && $silent !== null) $age = $s['reading_age_min'] * 60 + $silent;
    $stale = $link !== 'online' || $age === null || $age >= STALE_MINUTES * 60 || !empty($s['reading_stale']);

    $issues = [];
    $issue = function ($level, $text) use (&$issues) {
        $issues[] = ['level' => $level, 'text' => $text];
    };
    $last = $silent === null ? '' : ' Last heard ' . ago($silent) . '.';
    if ($link === 'offline') $issue('critical', 'Offline: no power, no Wi-Fi or no VPN.' . $last);
    elseif ($link === 'quiet') $issue('critical', 'Not sending updates.' . $last);
    if ($link === 'online' && isset(ALARMS[$s['alarm']])) {
        $text = ALARMS[$s['alarm']] . ' alarm';
        if (!empty($s['alarm_snoozed'])) {
            $left = is_num($s['snooze_left_s'] ?? null) ? $s['snooze_left_s'] : 0;
            $text .= ', snoozed for ' . max(1, (int)round($left / 60)) . ' more min';
        }
        $issue($s['alarm'] === 'HIGH' ? 'warning' : 'critical', $text);
    }
    if (!empty($s['sound_fault'])) $issue('critical', 'The speaker isn\'t working');
    if ($s['muted']) $issue('critical', 'Alarm sound is off');
    if ($link === 'online') {
        if (($s['nightscout_ok'] ?? null) === false) {
            $why = is_string($s['nightscout_error'] ?? null) && $s['nightscout_error'] !== '' ? $s['nightscout_error'] : 'no reply';
            $issue('warning', "Can't get readings from Nightscout: $why");
        } elseif ($stale && $s['alarm'] !== 'NO DATA') {
            $issue('warning', 'Its latest reading is old');
        }
        if (is_num($s['wifi_rssi'] ?? null) && $s['wifi_rssi'] < -80) $issue('warning', 'Weak Wi-Fi signal');
        if (in_array($s['last_restart'] ?? null, ['crash', 'watchdog', 'low voltage'], true) && $s['uptime_s'] < 86400)
            $issue('warning', 'Restarted by itself ' . ago($s['uptime_s']) . " ({$s['last_restart']})");
    }
    $own = own($id);
    return ['id' => $id, 'name' => name_of($id), 'link' => $link, 'age_s' => $age, 'stale' => $stale, 'issues' => $issues,
        'started' => $m['sent'] === null ? null : $m['sent'] - $s['uptime_s'],
        'address' => address_of($id, $s), 'own_address' => $own['host'] ?? '', 'has_password' => isset($own['password']), 'state' => $s];
}

// ---------------------------------------------------------------------------
//  Talking to a monitor's own settings page
// ---------------------------------------------------------------------------
class MonitorPage
{
    private $id;
    private $name;
    private $host;
    private $password;

    public function __construct($id, $state)
    {
        $this->id = $id;
        $this->name = name_of($id);
        $this->host = address_of($id, $state);
        if (!$this->host) throw new Problem("{$this->name} hasn't said where its settings page is. Enter its address under Details.");
        $this->password = own($id)['password'] ?? '';
    }

    private function request($method, $path, $body = '', $type = '', $timeout = 20)
    {
        $gone = new Problem("Can't reach {$this->name} at {$this->host}. Is it on, and can the web server reach it?");
        $s = @stream_socket_client('tcp://' . $this->host . (strpos($this->host, ':') === false ? ':80' : ''), $no, $why, 8);
        if (!$s) throw $gone;
        stream_set_timeout($s, $timeout);
        $out = "$method $path HTTP/1.1\r\nHost: {$this->host}\r\nConnection: close\r\n";
        if ($this->password !== '') $out .= 'Authorization: Basic ' . base64_encode('admin:' . $this->password) . "\r\n";
        if ($method === 'POST') $out .= "Content-Type: $type\r\nContent-Length: " . strlen($body) . "\r\n";
        $out .= "\r\n" . $body;
        for ($at = 0; $at < strlen($out); $at += $w) {
            $w = @fwrite($s, substr($out, $at, 8192));
            if (!$w) throw $gone;
        }
        $in = '';
        while (!feof($s) && strlen($in) < 200000) {
            $part = fread($s, 8192);
            if ($part === false || ($part === '' && stream_get_meta_data($s)['timed_out'])) break;
            $in .= $part;
            // the monitor may be slow to hang up, so stop once the whole answer is here
            if (preg_match('/^(.*?\r\n)\r\n/s', $in, $h) && preg_match('/^Content-Length: *([0-9]+)/mi', $h[1], $n)
                && strlen($in) >= strlen($h[0]) + $n[1]) break;
        }
        fclose($s);
        if (!preg_match('/^HTTP\/1\.[01] ([0-9]{3}).*?\r\n\r\n(.*)$/s', $in, $m)) throw $gone;
        if ($m[1] === '401')
            throw new Problem($this->password === '' ? "{$this->name} needs its settings page password."
                : "{$this->name} didn't accept the saved password.", 'password');
        if ($m[1] !== '200') throw new Problem("{$this->name} answered with error {$m[1]}.");
        return $m[2];
    }

    /** The boxes in the settings page's /save form. */
    private static function boxes($page)
    {
        if (!preg_match('/<form[^>]*action=.?\/save\b.*?<\/form>/s', $page, $form)) return [];
        preg_match_all('/<(input|select|option)\b((?:"[^"]*"|\'[^\']*\'|[^>"\'])*)>/', $form[0], $tags, PREG_SET_ORDER);
        $f = [];
        $select = '';
        foreach ($tags as $t) {
            preg_match_all('/([a-z]+)(?:=(?:"([^"]*)"|\'([^\']*)\'|([^\s"\']*)))?/i', $t[2], $found, PREG_SET_ORDER);
            $a = [];
            foreach ($found as $x) $a[$x[1]] = html_entity_decode(implode('', array_slice($x, 2)), ENT_QUOTES, 'UTF-8');
            $name = $a['name'] ?? '';
            if ($t[1] === 'select') $select = $name;
            elseif ($t[1] === 'option') {
                if (isset($a['selected']) || !isset($f[$select])) $f[$select] = $a['value'] ?? '';
            } elseif ($name !== '') $f[$name] = ($a['type'] ?? '') === 'checkbox' ? isset($a['checked']) : ($a['value'] ?? '');
        }
        return array_intersect_key($f, array_flip(array_merge(TEXT_FIELDS, TICK_FIELDS)));
    }

    private static function message($page)
    {
        return preg_match('/<div class=ok>(.*?)<\/div>/s', $page, $m) ? html_entity_decode($m[1], ENT_QUOTES, 'UTF-8') : '';
    }

    /** Its settings, after checking the address really is this monitor. */
    public function read()
    {
        $page = $this->request('GET', '/');
        if (strpos($page, 'Sends to <b>' . htmlspecialchars($this->id, ENT_COMPAT, 'UTF-8') . '/state</b>') === false)
            throw new Problem("{$this->host} isn't {$this->name}: something else is using that address. Nothing was changed.");
        $f = self::boxes($page);
        if (!isset($f['units'], $f['sound'], $f['flip'], $f['invert']))
            throw new Problem("{$this->name}'s settings page isn't one this dashboard knows.");
        return ['fields' => $f, 'open' => strpos($page, '<b>No password set.</b>') !== false];
    }

    public function save(array $changes)
    {
        $now = $this->read()['fields'];
        // Send what changed plus what the monitor can't do without: a tick box
        // that is left out means "off". Alarm levels left out stay exactly as they are.
        $send = ['units' => $now['units']];
        foreach (TEXT_FIELDS as $k)
            if (isset($changes[$k], $now[$k]) && is_scalar($changes[$k]) && trim((string)$changes[$k]) !== $now[$k])
                $send[$k] = trim((string)$changes[$k]);
        foreach (TICK_FIELDS as $k)
            if (isset($changes[$k]) ? $changes[$k] === true : $now[$k]) $send[$k] = 'on';
        $reply = $this->request('POST', '/save', http_build_query($send, '', '&'), 'application/x-www-form-urlencoded');
        return $this->read() + ['message' => self::message($reply) ?: 'Saved.'];
    }

    public function test_sound()
    {
        $this->read();
        return self::message($this->request('POST', '/test', '', 'application/x-www-form-urlencoded'));
    }

    public function upload($data)
    {
        $edge = 'nsdash' . bin2hex(random_bytes(12));
        $reply = $this->request('POST', '/update', "--$edge\r\nContent-Disposition: form-data; name=\"fw\"; filename=\"NightscoutMonitor.ino.bin\"\r\n"
            . "Content-Type: application/octet-stream\r\n\r\n" . $data . "\r\n--$edge--\r\n", "multipart/form-data; boundary=$edge", 60);
        if (strpos($reply, 'Firmware updated') === false)
            throw new Problem(self::message($reply) ?: "{$this->name} didn't accept the file.");
    }
}

// ---------------------------------------------------------------------------
//  Firmware files
// ---------------------------------------------------------------------------
function check_firmware($data)
{
    if (strlen($data) < 1000 || $data[0] !== "\xE9")
        throw new Problem('That isn\'t a firmware file. Use the one ending .ino.bin from Export Compiled Binary.');
    $board = CHIPS[unpack('v', substr($data, 12, 2))[1]] ?? null;
    if (!$board || !preg_match('/Running version <b>([0-9]+(?:\.[0-9]+)+)<\/b>/', $data, $m))
        throw new Problem('That isn\'t Nightscout Monitor firmware. Use the file ending .ino.bin, not the bootloader, partitions or merged one.');
    if (strlen($data) > MAX_FIRMWARE) throw new Problem('That file is too big for the monitors.');
    return ['board' => $board, 'version' => $m[1], 'size' => strlen($data)];
}
