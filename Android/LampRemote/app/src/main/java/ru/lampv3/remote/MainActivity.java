package ru.lampv3.remote;

import android.Manifest;
import android.app.Activity;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Bundle;
import android.text.InputType;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

public final class MainActivity extends Activity {
    private final List<Button> commandButtons = new ArrayList<>();
    private BleClient ble;
    private EditText tokenInput;
    private TextView connectionStatus;
    private TextView showStatus;
    private TextView lampsStatus;
    private SeekBar brightnessControl;
    private boolean brightnessChanging;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        int padding = dp(18);
        layout.setPadding(padding, padding, padding, padding);
        ScrollView scroll = new ScrollView(this);
        scroll.addView(layout);
        setContentView(scroll);

        TextView title = new TextView(this);
        title.setText("Lamp v3 — резервный пульт");
        title.setTextSize(24);
        layout.addView(title);

        connectionStatus = new TextView(this);
        connectionStatus.setTextSize(17);
        connectionStatus.setPadding(0, dp(12), 0, dp(8));
        layout.addView(connectionStatus);

        addButton(layout, "Подключить по Bluetooth", null);
        addButton(layout, "Огонь · 5 минут", "timer");
        addButton(layout, "Перебивка", "interlude");
        addButton(layout, "Ожидание", "perlin");
        addButton(layout, "Градиент", "gradient");
        addButton(layout, "Сирена", "siren");
        addButton(layout, "Погасить", "off");

        TextView brightnessLabel = new TextView(this);
        brightnessLabel.setText("Яркость");
        brightnessLabel.setPadding(0, dp(14), 0, 0);
        layout.addView(brightnessLabel);
        brightnessControl = new SeekBar(this);
        brightnessControl.setMax(254);
        brightnessControl.setProgress(63);
        brightnessControl.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
            }

            @Override
            public void onStartTrackingTouch(SeekBar seekBar) {
                brightnessChanging = true;
            }

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {
                brightnessChanging = false;
                send("brightness " + (seekBar.getProgress() + 1));
            }
        });
        layout.addView(brightnessControl);

        showStatus = new TextView(this);
        showStatus.setTextSize(18);
        showStatus.setPadding(0, dp(16), 0, dp(8));
        layout.addView(showStatus);

        lampsStatus = new TextView(this);
        lampsStatus.setTextSize(16);
        layout.addView(lampsStatus);

        TextView tokenLabel = new TextView(this);
        tokenLabel.setText("Токен хаба — вводится один раз");
        tokenLabel.setPadding(0, dp(18), 0, 0);
        layout.addView(tokenLabel);
        tokenInput = new EditText(this);
        tokenInput.setSingleLine(true);
        tokenInput.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        tokenInput.setHint("32 символа из hub-token");
        tokenInput.setText(getPreferences(MODE_PRIVATE).getString("token", ""));
        layout.addView(tokenInput);

        ble = new BleClient(this, new BleClient.Listener() {
            @Override
            public void onState(String text, boolean connected) {
                connectionStatus.setText(text);
                setControlsEnabled(connected);
            }

            @Override
            public void onStatus(JSONObject status) {
                showStatus(status);
            }
        });
        setControlsEnabled(false);
        connect();
    }

    private void addButton(LinearLayout layout, String text, String command) {
        Button button = new Button(this);
        button.setText(text);
        button.setTextSize(18);
        button.setMinHeight(dp(52));
        button.setOnClickListener(view -> {
            if (command == null) connect();
            else send(command);
        });
        layout.addView(button);
        if (command != null) commandButtons.add(button);
    }

    private void setControlsEnabled(boolean enabled) {
        for (Button button : commandButtons) button.setEnabled(enabled);
        brightnessControl.setEnabled(enabled);
    }

    private void send(String command) {
        String token = tokenInput.getText().toString().trim();
        if (token.length() != 32) {
            connectionStatus.setText("Введите 32-символьный токен хаба");
            return;
        }
        getPreferences(MODE_PRIVATE).edit().putString("token", token).apply();
        if (!ble.send(token, command)) connectionStatus.setText("Хаб ещё не готов к команде");
    }

    private void showStatus(JSONObject status) {
        if (!status.optBoolean("h", false)) {
            showStatus.setText("HTTP-хаб на Orange Pi недоступен");
            lampsStatus.setText("");
            return;
        }
        String effect = status.optString("e", "unknown");
        String summary = "Сцена: " + effect + "\nЛампы на связи: " + status.optInt("o") + "/" + status.optInt("t")
                + "\nПодтвердили: " + status.optInt("a");
        long remaining = status.optLong("r");
        if (remaining > 0) {
            summary += String.format(Locale.getDefault(), "\nОсталось: %02d:%02d", remaining / 60000, remaining / 1000 % 60);
        }
        showStatus.setText(summary);
        if (!brightnessChanging) brightnessControl.setProgress(Math.max(0, status.optInt("b", 64) - 1));

        JSONArray lamps = status.optJSONArray("l");
        StringBuilder rows = new StringBuilder();
        if (lamps != null) {
            for (int i = 0; i < lamps.length(); i++) {
                JSONArray lamp = lamps.optJSONArray(i);
                if (lamp == null) continue;
                int flags = lamp.optInt(1);
                String state = (flags & 4) != 0 ? "поиск подсветкой"
                        : (flags & 1) == 0 ? "нет связи"
                        : (flags & 2) != 0 ? "сцена применена" : "синхронизация";
                rows.append(String.format(Locale.getDefault(), "Лампа %02d — %s", lamp.optInt(0), state));
                if (i + 1 < lamps.length()) rows.append('\n');
            }
        }
        lampsStatus.setText(rows);
    }

    private void connect() {
        List<String> permissions = new ArrayList<>();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            permissions.add(Manifest.permission.BLUETOOTH_SCAN);
            permissions.add(Manifest.permission.BLUETOOTH_CONNECT);
        } else {
            permissions.add(Manifest.permission.ACCESS_COARSE_LOCATION);
            permissions.add(Manifest.permission.ACCESS_FINE_LOCATION);
        }
        List<String> missing = new ArrayList<>();
        for (String permission : permissions) {
            if (checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED) missing.add(permission);
        }
        if (!missing.isEmpty()) {
            requestPermissions(missing.toArray(new String[0]), 1);
        } else {
            ble.connect();
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (grantResults.length == 0) {
            connectionStatus.setText("Для Bluetooth-пульта нужны разрешения");
            return;
        }
        for (int result : grantResults) {
            if (result != PackageManager.PERMISSION_GRANTED) {
                connectionStatus.setText("Для Bluetooth-пульта нужны разрешения");
                return;
            }
        }
        ble.connect();
    }

    @Override
    protected void onPause() {
        super.onPause();
        if (tokenInput != null) {
            getPreferences(MODE_PRIVATE).edit().putString("token", tokenInput.getText().toString().trim()).apply();
        }
    }

    @Override
    protected void onDestroy() {
        if (ble != null) ble.close();
        super.onDestroy();
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }
}
