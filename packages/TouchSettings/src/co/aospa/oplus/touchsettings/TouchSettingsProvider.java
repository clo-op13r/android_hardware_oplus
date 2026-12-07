package co.aospa.oplus.touchsettings;

import static com.android.settingslib.drawer.TileUtils.META_DATA_PREFERENCE_GROUP_KEY;
import static com.android.settingslib.drawer.TileUtils.META_DATA_PREFERENCE_KEYHINT;

import android.os.Binder;
import android.os.Bundle;
import android.os.Process;
import android.os.RemoteException;
import android.os.ServiceManager;
import android.os.UserHandle;
import android.util.Log;

import com.android.settingslib.drawer.EntriesProvider;
import com.android.settingslib.drawer.EntryController;
import com.android.settingslib.drawer.ProviderSwitch;

import java.util.ArrayList;
import java.util.List;

import vendor.oplus.hardware.touch.IOplusTouch;

public final class TouchSettingsProvider extends EntriesProvider {
    private static final String TAG = "OplusTouchSettings";
    private static final String DISPLAY_CATEGORY = "com.android.settings.category.ia.display";
    private static final String TOUCH_CONTROLS_GROUP = "oplus_touch_controls";
    private static final String TOUCH_SERVICE = IOplusTouch.DESCRIPTOR + "/default";
    private static final int PRIMARY_PANEL = 0;
    // OplusTouch game switch and glove mode node IDs.
    private static final int GAME_SWITCH = 26;
    private static final int REPORT_RATE = 182;
    private static final int GLOVE_MODE = 192;
    // REPORT_RATE takes Hz rather than a boolean ("1" maps to low-power mode).
    private static final String[] REPORT_RATE_HIGH_CANDIDATES = {"360", "240"};
    private static final int REPORT_RATE_MIN_HIGH_HZ = 180;

    @Override
    protected List<EntryController> createEntryControllers() {
        return List.of(
                new TouchSwitch("oplus_high_touch_polling_rate",
                        R.string.polling_title, R.string.polling_description, GAME_SWITCH, REPORT_RATE),
                new TouchSwitch("oplus_glove_mode",
                        R.string.glove_title, R.string.glove_description, GLOVE_MODE));
    }

    @Override
    public Bundle call(String method, String arg, Bundle extras) {
        // ContentProvider.call does not enforce the provider's read/write permission.
        if (Binder.getCallingUid() != Process.SYSTEM_UID
                || UserHandle.myUserId() != UserHandle.USER_SYSTEM) {
            return null;
        }

        final long identity = Binder.clearCallingIdentity();
        try {
            final Bundle result = super.call(method, arg, extras);
            if (result != null && METHOD_GET_ENTRY_DATA.equals(method)) {
                final ArrayList<Bundle> entries = result.getParcelableArrayList(
                        EXTRA_ENTRY_DATA, Bundle.class);
                if (entries != null) {
                    final ArrayList<Bundle> available = new ArrayList<>(entries);
                    available.removeIf(entry -> {
                        final TouchSwitch control = (TouchSwitch) getController(
                                entry.getString(META_DATA_PREFERENCE_KEYHINT));
                        return control.readState() == null;
                    });
                    result.putParcelableArrayList(EXTRA_ENTRY_DATA, available);
                }
            }
            return result;
        } finally {
            Binder.restoreCallingIdentity(identity);
        }
    }

    private static IOplusTouch getTouch() {
        return IOplusTouch.Stub.asInterface(ServiceManager.checkService(TOUCH_SERVICE));
    }

    static Boolean parseState(String response) {
        return parseState(-1, response);
    }

    static Boolean parseState(int node, String response) {
        if (response == null) {
            return null;
        }
        // Some devices append metadata after ',' (game mode) or ':' (glove mode e.g. "0:0").
        int comma = response.indexOf(',');
        int colon = response.indexOf(':');
        int separator = comma < 0 ? colon : (colon < 0 ? comma : Math.min(comma, colon));
        String mode = (separator < 0 ? response : response.substring(0, separator)).trim();
        if (node == REPORT_RATE) {
            try {
                int val = Integer.parseInt(mode);
                if (val <= 1 || val == 120) {
                    return false;
                }
                if (val >= REPORT_RATE_MIN_HIGH_HZ) {
                    return true;
                }
                return null;
            } catch (NumberFormatException e) {
                return null;
            }
        }
        return switch (mode) {
            case "0" -> false;
            case "1" -> true;
            default -> null;
        };
    }

    private final class TouchSwitch extends EntryController implements ProviderSwitch {
        private final String key;
        private final int[] nodes;
        private final int title;
        private final int summary;

        TouchSwitch(String key, int title, int summary, int... nodes) {
            this.key = key;
            this.nodes = nodes;
            this.title = title;
            this.summary = summary;
        }

        @Override
        public String getKey() {
            return key;
        }

        @Override
        protected MetaData getMetaData() {
            if (!"oplus_high_touch_polling_rate".equals(key)) {
                return new MetaData(DISPLAY_CATEGORY).setTitle(title).setSummary(summary);
            }
            return new MetaData(DISPLAY_CATEGORY) {
                @Override
                protected Bundle build() {
                    final Bundle bundle = super.build();
                    bundle.putString(META_DATA_PREFERENCE_GROUP_KEY, TOUCH_CONTROLS_GROUP);
                    return bundle;
                }
            }.setTitle(title).setSummary(summary);
        }

        private int resolveNode(IOplusTouch touch) throws RemoteException {
            if (touch == null) {
                return -1;
            }
            for (int candidate : nodes) {
                if (touch.isTouchNodeSupport(PRIMARY_PANEL, candidate) > 0) {
                    return candidate;
                }
            }
            return -1;
        }

        private Boolean readState(IOplusTouch touch) throws RemoteException {
            final int node = resolveNode(touch);
            if (node < 0) {
                return null;
            }
            return parseState(node, touch.touchReadNodeFile(PRIMARY_PANEL, node));
        }

        synchronized Boolean readState() {
            try {
                return readState(getTouch());
            } catch (RemoteException | RuntimeException e) {
                Log.w(TAG, "Could not read touch node for " + key, e);
                return null;
            }
        }

        @Override
        public boolean isSwitchChecked() {
            return Boolean.TRUE.equals(readState());
        }

        @Override
        public synchronized boolean onSwitchCheckedChanged(boolean checked) {
            try {
                final IOplusTouch touch = getTouch();
                final int node = resolveNode(touch);
                if (node < 0) {
                    return false;
                }
                final Boolean current = parseState(node, touch.touchReadNodeFile(PRIMARY_PANEL, node));
                if (current == null) {
                    return false;
                }
                if (current == checked) {
                    return true;
                }
                if (checked && node == REPORT_RATE) {
                    for (String rate : REPORT_RATE_HIGH_CANDIDATES) {
                        int result = touch.touchWriteNodeFile(PRIMARY_PANEL, node, rate);
                        if (result >= 0 && Boolean.TRUE.equals(
                                parseState(node, touch.touchReadNodeFile(PRIMARY_PANEL, node)))) {
                            return true;
                        }
                    }
                    return false;
                }
                final String value = checked ? "1" : "0";
                int result = touch.touchWriteNodeFile(PRIMARY_PANEL, node, value);
                return result >= 0 && Boolean.valueOf(checked).equals(
                        parseState(node, touch.touchReadNodeFile(PRIMARY_PANEL, node)));
            } catch (RemoteException | RuntimeException e) {
                Log.w(TAG, "Could not update touch node " + key, e);
                return false;
            }
        }

        @Override
        public String getSwitchErrorMessage(boolean attemptedChecked) {
            return getContext().getString(R.string.write_failed);
        }
    }
}
