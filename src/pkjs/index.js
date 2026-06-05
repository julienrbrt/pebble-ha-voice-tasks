var Clay = require('@rebble/clay');
var clayConfig = require('./config');
var clay = new Clay(clayConfig, null, { autoHandleEvents: false });

function getConfig() {
  return {
    haUrl: localStorage.getItem('ha_url') || 'http://homeassistant.local:8123',
    haToken: localStorage.getItem('ha_token') || '',
    todoEntity: localStorage.getItem('ha_entity') || 'todo.personal_tasks'
  };
}

function haRequest(method, path, body, callback) {
  var cfg = getConfig();
  var url = cfg.haUrl.replace(/\/+$/, '') + path;
  var xhr = new XMLHttpRequest();

  xhr.timeout = 10000;

  xhr.onload = function() {
    console.log('HA ' + method + ' ' + path + ' -> ' + this.status + ' ' + this.responseText.substring(0, 200));
    if (this.status >= 200 && this.status < 300) {
      callback(null, this.responseText);
    } else {
      callback('HTTP ' + this.status + ': ' + this.responseText.substring(0, 80));
    }
  };
  xhr.onerror = function() {
    console.log('HA request network error');
    callback('Network error');
  };
  xhr.ontimeout = function() {
    console.log('HA request timed out');
    callback('Timeout');
  };

  try {
    xhr.open(method, url, true);
    xhr.setRequestHeader('Authorization', 'Bearer ' + cfg.haToken);
    xhr.setRequestHeader('Content-Type', 'application/json');
    xhr.send(body ? JSON.stringify(body) : null);
  } catch(e) {
    callback('XHR error: ' + e.message);
  }
}

function completeTask(itemName) {
  var cfg = getConfig();
  haRequest('POST', '/api/services/todo/update_item', {
    entity_id: cfg.todoEntity,
    item: itemName,
    status: 'completed'
  }, function(err) {
    if (err) {
      Pebble.sendAppMessage({ 'ERROR_MSG': err.substring(0, 60) });
      return;
    }
    fetchTasks();
  });
}

function sendTaskToHA(text) {
  var cfg = getConfig();
  if (!cfg.haToken) {
    Pebble.sendAppMessage({ 'ERROR_MSG': 'No token. Open Settings.' });
    return;
  }

  haRequest('POST', '/api/services/todo/add_item', {
    entity_id: cfg.todoEntity,
    item: text
  }, function(err) {
    if (err) {
      Pebble.sendAppMessage({ 'ERROR_MSG': err.substring(0, 60) });
      return;
    }
    Pebble.sendAppMessage({ 'HA_STATUS': 1 });
  });
}

function fetchTasks() {
  var cfg = getConfig();
  if (!cfg.haToken) {
    Pebble.sendAppMessage({ 'ERROR_MSG': 'No token. Open Settings.' });
    return;
  }

  haRequest('POST', '/api/services/todo/get_items?return_response', {
    entity_id: cfg.todoEntity,
    status: ['needs_action']
  }, function(err, responseText) {
    if (err) {
      Pebble.sendAppMessage({ 'ERROR_MSG': err.substring(0, 60) });
      return;
    }

    var items = [];
    try {
      var json = JSON.parse(responseText);
      var data = json.service_response || json;
      var list = data[cfg.todoEntity];
      if (!list && json[cfg.todoEntity]) {
        list = json[cfg.todoEntity];
      }
      if (list && list.items) {
        for (var i = 0; i < list.items.length && i < 5; i++) {
          items.push(list.items[i].summary || 'Untitled');
        }
      }
    } catch (e) {
      console.log('Parse error: ' + e.message);
      Pebble.sendAppMessage({ 'ERROR_MSG': 'Parse error' });
      return;
    }

    var msg = { 'TASK_COUNT': items.length };
    var taskKeys = ['TASK_1', 'TASK_2', 'TASK_3', 'TASK_4', 'TASK_5'];
    for (var j = 0; j < items.length; j++) {
      msg[taskKeys[j]] = items[j].substring(0, 60);
    }
    Pebble.sendAppMessage(msg);
  });
}

Pebble.addEventListener('showConfiguration', function(e) {
  Pebble.openURL(clay.generateUrl());
});

Pebble.addEventListener('webviewclosed', function(e) {
  if (e && !e.response) return;
  var rawSettings = clay.getSettings(e.response, false);
  if (rawSettings.HAUrl && rawSettings.HAUrl.value) {
    localStorage.setItem('ha_url', rawSettings.HAUrl.value);
  }
  if (rawSettings.HAToken && rawSettings.HAToken.value) {
    localStorage.setItem('ha_token', rawSettings.HAToken.value);
  }
  if (rawSettings.HAEntity && rawSettings.HAEntity.value) {
    localStorage.setItem('ha_entity', rawSettings.HAEntity.value);
  }
  localStorage.setItem('ha_configured', '1');
  Pebble.sendAppMessage({ 'HA_CONFIGURED': 1 });
  console.log('Settings saved. Token: ' + (getConfig().haToken ? 'yes' : 'no'));
});

Pebble.addEventListener('ready', function(e) {
  console.log('HA Voice Tasks pkjs ready');
  var cfg = getConfig();
  if (cfg.haToken || localStorage.getItem('ha_configured')) {
    Pebble.sendAppMessage({ 'HA_CONFIGURED': 1 });
  }
});

Pebble.addEventListener('appmessage', function(e) {
  console.log('AppMessage: ' + JSON.stringify(e.payload));
  if (e.payload['SEND_TO_HA'] && e.payload['VOICE_TEXT']) {
    sendTaskToHA(e.payload['VOICE_TEXT']);
  }
  if (e.payload['REQUEST_TASKS']) {
    fetchTasks();
  }
  if (e.payload['COMPLETE_TASK'] && e.payload['VOICE_TEXT']) {
    completeTask(e.payload['VOICE_TEXT']);
  }
});
