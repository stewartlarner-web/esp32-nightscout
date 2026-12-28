<?php
// Fill these in, save the file, then open the page in your browser.
return [
    // The password for this web page (8 characters or more)
    'page_password' => '',

    // Your MQTT broker's address. Either:
    //   '192.168.88.10'            plain MQTT, for a broker on your home network
    //   'wss://mqtt.example.com'   secure WebSockets, for a broker behind a Cloudflare Tunnel
    'mqtt_host' => '',
    'mqtt_port' => 1883,            // plain MQTT only; wss:// uses 443 unless its address says otherwise

    // The broker login
    'mqtt_user' => '',
    'mqtt_password' => '',
];
