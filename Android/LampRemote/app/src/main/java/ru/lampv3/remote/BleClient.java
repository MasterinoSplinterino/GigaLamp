package ru.lampv3.remote;

import android.annotation.SuppressLint;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothManager;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanFilter;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelUuid;

import org.json.JSONException;
import org.json.JSONObject;

import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.Collections;
import java.util.Queue;
import java.util.UUID;

@SuppressLint("MissingPermission")
final class BleClient {
    interface Listener {
        void onState(String text, boolean connected);
        void onStatus(JSONObject status);
    }

    private static final String SERVICE_UUID = "6c616d70-7603-4000-8000-000000000001";
    private static final String COMMAND_UUID = "6c616d70-7603-4000-8000-000000000002";
    private static final String STATUS_UUID = "6c616d70-7603-4000-8000-000000000003";
    private static final UUID CLIENT_CONFIGURATION = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");

    private final Context context;
    private final Listener listener;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final BluetoothAdapter adapter;
    private final Queue<byte[]> commands = new ArrayDeque<>();
    private BluetoothLeScanner scanner;
    private BluetoothGatt gatt;
    private BluetoothGattCharacteristic commandCharacteristic;
    private BluetoothGattCharacteristic statusCharacteristic;
    private boolean closed;
    private boolean ready;
    private boolean busy;

    BleClient(Context context, Listener listener) {
        this.context = context.getApplicationContext();
        this.listener = listener;
        BluetoothManager manager = context.getSystemService(BluetoothManager.class);
        adapter = manager == null ? null : manager.getAdapter();
    }

    private final ScanCallback scanCallback = new ScanCallback() {
        @Override
        public void onScanResult(int callbackType, ScanResult result) {
            stopScan();
            state("Подключение к хабу…", false);
            gatt = result.getDevice().connectGatt(context, false, gattCallback, BluetoothDevice.TRANSPORT_LE);
            if (gatt == null) reconnect();
        }

        @Override
        public void onScanFailed(int errorCode) {
            state("Ошибка поиска Bluetooth: " + errorCode, false);
            reconnect();
        }
    };

    private final BluetoothGattCallback gattCallback = new BluetoothGattCallback() {
        @Override
        public void onConnectionStateChange(BluetoothGatt nextGatt, int status, int newState) {
            if (status == BluetoothGatt.GATT_SUCCESS && newState == BluetoothGatt.STATE_CONNECTED) {
                gatt = nextGatt;
                state("Запрос возможностей хаба…", false);
                if (!nextGatt.requestMtu(247)) nextGatt.discoverServices();
            } else {
                ready = false;
                busy = false;
                commands.clear();
                nextGatt.close();
                if (gatt == nextGatt) gatt = null;
                state("Хаб недоступен. Повторное подключение…", false);
                reconnect();
            }
        }

        @Override
        public void onMtuChanged(BluetoothGatt nextGatt, int mtu, int status) {
            nextGatt.discoverServices();
        }

        @Override
        public void onServicesDiscovered(BluetoothGatt nextGatt, int status) {
            BluetoothGattCharacteristic command = nextGatt.getService(UUID.fromString(SERVICE_UUID)) == null
                    ? null : nextGatt.getService(UUID.fromString(SERVICE_UUID)).getCharacteristic(UUID.fromString(COMMAND_UUID));
            BluetoothGattCharacteristic state = nextGatt.getService(UUID.fromString(SERVICE_UUID)) == null
                    ? null : nextGatt.getService(UUID.fromString(SERVICE_UUID)).getCharacteristic(UUID.fromString(STATUS_UUID));
            if (command == null || state == null) {
                nextGatt.disconnect();
                return;
            }
            commandCharacteristic = command;
            statusCharacteristic = state;
            busy = true;
            nextGatt.setCharacteristicNotification(state, true);
            BluetoothGattDescriptor descriptor = state.getDescriptor(CLIENT_CONFIGURATION);
            if (descriptor == null) {
                busy = false;
                nextGatt.disconnect();
                return;
            }
            descriptor.setValue(BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
            if (!nextGatt.writeDescriptor(descriptor)) {
                busy = false;
                nextGatt.disconnect();
            }
        }

        @Override
        public void onDescriptorWrite(BluetoothGatt nextGatt, BluetoothGattDescriptor descriptor, int status) {
            if (status != BluetoothGatt.GATT_SUCCESS) {
                nextGatt.disconnect();
                return;
            }
            busy = false;
            ready = true;
            state("Хаб подключён по Bluetooth", true);
            readStatus();
        }

        @Override
        public void onCharacteristicWrite(BluetoothGatt nextGatt, BluetoothGattCharacteristic characteristic, int status) {
            commands.poll();
            busy = false;
            sendNext();
        }

        @Override
        public void onCharacteristicRead(BluetoothGatt nextGatt, BluetoothGattCharacteristic characteristic, int status) {
            receiveStatus(characteristic.getValue());
            busy = false;
            sendNext();
        }

        @Override
        public void onCharacteristicRead(BluetoothGatt nextGatt, BluetoothGattCharacteristic characteristic, byte[] value, int status) {
            receiveStatus(value);
            busy = false;
            sendNext();
        }

        @Override
        public void onCharacteristicChanged(BluetoothGatt nextGatt, BluetoothGattCharacteristic characteristic) {
            receiveStatus(characteristic.getValue());
        }

        @Override
        public void onCharacteristicChanged(BluetoothGatt nextGatt, BluetoothGattCharacteristic characteristic, byte[] value) {
            receiveStatus(value);
        }
    };

    private final Runnable poll = new Runnable() {
        @Override
        public void run() {
            readStatus();
            if (!closed) handler.postDelayed(this, 1500);
        }
    };

    void connect() {
        if (closed) return;
        if (adapter == null) {
            state("Bluetooth LE не поддерживается", false);
            return;
        }
        if (!adapter.isEnabled()) {
            state("Включите Bluetooth и нажмите «Подключить»", false);
            return;
        }
        stopScan();
        if (gatt != null) {
            gatt.close();
            gatt = null;
        }
        ready = false;
        busy = false;
        scanner = adapter.getBluetoothLeScanner();
        if (scanner == null) {
            state("Bluetooth LE недоступен", false);
            return;
        }
        ScanFilter filter = new ScanFilter.Builder().setServiceUuid(ParcelUuid.fromString(SERVICE_UUID)).build();
        ScanSettings settings = new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build();
        state("Поиск хаба по Bluetooth…", false);
        scanner.startScan(Collections.singletonList(filter), settings, scanCallback);
        handler.removeCallbacks(poll);
        handler.postDelayed(poll, 1500);
    }

    boolean send(String token, String command) {
        if (!ready || commands.size() >= 4) return false;
        try {
            JSONObject message = new JSONObject();
            message.put("token", token);
            message.put("command", command);
            commands.offer(message.toString().getBytes(StandardCharsets.UTF_8));
            sendNext();
            return true;
        } catch (JSONException error) {
            return false;
        }
    }

    private void sendNext() {
        if (!ready || busy || commands.isEmpty() || gatt == null) return;
        busy = true;
        commandCharacteristic.setValue(commands.peek());
        if (!gatt.writeCharacteristic(commandCharacteristic)) {
            busy = false;
            commands.clear();
            state("Не удалось отправить команду", true);
        }
    }

    private void readStatus() {
        if (!ready || busy || gatt == null) return;
        busy = true;
        if (!gatt.readCharacteristic(statusCharacteristic)) busy = false;
    }

    private void receiveStatus(byte[] value) {
        if (value == null) return;
        try {
            JSONObject status = new JSONObject(new String(value, StandardCharsets.UTF_8));
            handler.post(() -> listener.onStatus(status));
        } catch (JSONException ignored) {
        }
    }

    private void state(String text, boolean connected) {
        handler.post(() -> listener.onState(text, connected));
    }

    private void reconnect() {
        if (!closed) handler.postDelayed(this::connect, 1500);
    }

    private void stopScan() {
        if (scanner != null && adapter != null && adapter.isEnabled()) {
            try {
                scanner.stopScan(scanCallback);
            } catch (RuntimeException ignored) {
            }
        }
    }

    void close() {
        closed = true;
        ready = false;
        handler.removeCallbacksAndMessages(null);
        stopScan();
        if (gatt != null) {
            gatt.disconnect();
            gatt.close();
            gatt = null;
        }
    }
}
