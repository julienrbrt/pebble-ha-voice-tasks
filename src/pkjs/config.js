module.exports = [
  {
    "type": "heading",
    "defaultValue": "Home Assistant Settings"
  },
  {
    "type": "text",
    "defaultValue": "Configure your Home Assistant connection. First enter URL and token, save, then reopen to pick a todo list."
  },
  {
    "type": "section",
    "items": [
      {
        "type": "heading",
        "defaultValue": "Connection"
      },
      {
        "type": "input",
        "messageKey": "HAUrl",
        "label": "HA URL",
        "defaultValue": "http://homeassistant.local:8123",
        "description": "Your Home Assistant base URL"
      },
      {
        "type": "input",
        "messageKey": "HAToken",
        "label": "Access Token",
        "defaultValue": "",
        "description": "Long-lived access token from HA Profile > Security"
      },
      {
        "type": "input",
        "messageKey": "HAEntity",
        "label": "Todo Entity ID",
        "defaultValue": "todo.personal_tasks",
        "description": "Entity ID (e.g. todo.shopping, todo.work_tasks). Check HA Settings > Devices > todo lists."
      }
    ]
  },
  {
    "type": "section",
    "items": [
      {
        "type": "heading",
        "defaultValue": "Common Entity IDs"
      },
      {
        "type": "text",
        "defaultValue": "todo.personal_tasks, todo.shopping_list, todo.groceries"
      }
    ]
  },
  {
    "type": "submit",
    "defaultValue": "Save Settings"
  }
];
