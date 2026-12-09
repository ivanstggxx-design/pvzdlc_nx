package io.github.aks796.pvzdlc;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.res.AssetManager;
import android.database.Cursor;
import android.provider.OpenableColumns;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

/* Mixed Bag launcher: the user supplies the already-patched 32-bit game executable and Mixed Bag's main.pak.
 * No DLC Edition Enigma extraction or DLC xdelta application is performed here. */
public class MixedBagSetupActivity extends Activity {
    private static final int PICK_EXE = 1, PICK_PAK = 2;
    private TextView text;
    private ProgressBar bar;
    private Button pick;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER);
        box.setBackgroundColor(Color.BLACK);
        box.setPadding(48, 32, 48, 32);

        text = new TextView(this);
        text.setTextColor(Color.WHITE);
        text.setTextSize(18);
        text.setGravity(Gravity.CENTER);

        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(1000);
        bar.setVisibility(View.GONE);

        pick = new Button(this);
        pick.setText("Choose Mixed Bag EXE");
        pick.setOnClickListener(v -> choose(PICK_EXE));

        box.addView(text, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = 28;
        box.addView(bar, lp);
        LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        bp.topMargin = 28;
        box.addView(pick, bp);
        setContentView(box);

        text.setText("Preparing Plants vs. Zombies: Mixed Bag…");
        new Thread(() -> {
            String err = copyPictures();
            runOnUiThread(() -> {
                if (err != null) show(err, false);
                else if (gameReady()) startGame();
                else if (new File(gameDir(), "dlc_game.exe").isFile()) {
                    show("Executable already copied. Now choose the Mixed Bag main.pak file.", true);
                    pick.setText("Choose main.pak");
                    pick.setOnClickListener(v -> choose(PICK_PAK));
                } else {
                    show(INSTRUCTIONS, true);
                    pick.setText("Choose Mixed Bag EXE");
                    pick.setOnClickListener(v -> choose(PICK_EXE));
                }
            });
        }).start();
    }

    private static final String INSTRUCTIONS =
            "Select your already-patched Plants vs. Zombies: Mixed Bag executable first, then select the main.pak file " +
            "from the Mixed Bag package. The app copies both into its private game folder. The original game files " +
            "must be obtained separately; this app does not include them.";

    private File gameDir() {
        File d = getExternalFilesDir(null);
        return d != null ? d : getFilesDir();
    }

    private boolean gameReady() {
        File d = gameDir();
        File exe = new File(d, "dlc_game.exe");
        File pak = new File(d, "main.pak");
        boolean ready = exe.isFile() && exe.length() > 4096 && pak.isFile()
                && pak.length() >= 16L * 1024L * 1024L;
        if (!ready && pak.exists()) {
            appendSetupLog("GAME_NOT_READY exeBytes=" + exe.length() + " pakBytes=" + pak.length()
                    + " minimumPakBytes=16777216");
        }
        return ready;
    }

    private void show(String message, boolean canPick) {
        text.setText(message);
        bar.setVisibility(View.GONE);
        pick.setVisibility(canPick ? View.VISIBLE : View.GONE);
    }

    private void startGame() {
        startActivity(new Intent(this, GameActivity.class));
        finish();
    }

    private void choose(int request) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startActivityForResult(i, request);
    }

    private void appendSetupLog(String message) {
        File log = new File(gameDir(), "setup.log");
        try (FileOutputStream out = new FileOutputStream(log, true)) {
            String line = System.currentTimeMillis() + " " + message + "\\n";
            out.write(line.getBytes("UTF-8"));
            out.flush();
        } catch (Exception ignored) { }
    }

    private String copyOut(Uri uri, File destination) {
        File temp = new File(destination.getPath() + ".part");
        String displayName = "unknown";
        long expected = -1;
        try (Cursor cursor = getContentResolver().query(uri,
                new String[]{OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE},
                null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                int nameCol = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                int sizeCol = cursor.getColumnIndex(OpenableColumns.SIZE);
                if (nameCol >= 0) displayName = cursor.getString(nameCol);
                if (sizeCol >= 0 && !cursor.isNull(sizeCol)) expected = cursor.getLong(sizeCol);
            }
        } catch (Exception e) {
            appendSetupLog("METADATA_WARNING " + e.getClass().getSimpleName() + ": " + e.getMessage());
        }

        appendSetupLog("COPY_BEGIN target=" + destination.getName() + " source=" + displayName
                + " declaredBytes=" + expected);
        try (InputStream in = getContentResolver().openInputStream(uri);
             FileOutputStream out = new FileOutputStream(temp)) {
            if (in == null) {
                temp.delete();
                appendSetupLog("COPY_FAIL reason=input_stream_null source=" + displayName);
                return "The selected file couldn't be opened.";
            }
            byte[] buf = new byte[1 << 20];
            long done = 0;
            for (int n; (n = in.read(buf)) != -1;) {
                if (n == 0) continue;
                out.write(buf, 0, n);
                done += n;
                final int progress = expected > 0
                        ? (int)Math.min(1000L, done * 1000L / expected)
                        : (int)Math.min(1000L, done / (1 << 20));
                runOnUiThread(() -> bar.setProgress(progress));
            }
            out.flush();
            out.getFD().sync();
            long tempBytes = temp.length();
            appendSetupLog("COPY_FINISHED source=" + displayName + " declaredBytes=" + expected
                    + " copiedBytes=" + done + " tempBytes=" + tempBytes);
            if (tempBytes <= 0 || done != tempBytes) {
                temp.delete();
                appendSetupLog("COPY_FAIL reason=temp_length_mismatch");
                return "The copied file failed its size check. Please select the file again.";
            }
            if (expected >= 0 && done != expected) {
                temp.delete();
                appendSetupLog("COPY_FAIL reason=source_size_mismatch expected=" + expected + " actual=" + done);
                return "The selected file was not copied completely (expected " + expected
                        + " bytes, received " + done + "). Please select main.pak again.";
            }
            if (destination.exists() && !destination.delete()) {
                temp.delete();
                appendSetupLog("COPY_FAIL reason=old_destination_not_removable");
                return "Couldn't replace the previous game file.";
            }
            if (!temp.renameTo(destination)) {
                temp.delete();
                appendSetupLog("COPY_FAIL reason=rename_failed");
                return "Couldn't save the selected file in the app's game folder.";
            }
            appendSetupLog("COPY_OK target=" + destination.getName() + " bytes=" + destination.length());
            return null;
        } catch (Exception e) {
            temp.delete();
            appendSetupLog("COPY_EXCEPTION " + e.getClass().getSimpleName() + ": " + e.getMessage());
            return "The selected file couldn't be copied: " + e.getMessage();
        }
    }

    private static boolean readFully(InputStream in, byte[] data) throws java.io.IOException {
        int offset = 0;
        while (offset < data.length) {
            int n = in.read(data, offset, data.length - offset);
            if (n < 0) return false;
            offset += n;
        }
        return true;
    }

    private static boolean skipFully(InputStream in, long count) throws java.io.IOException {
        long left = count;
        while (left > 0) {
            long n = in.skip(left);
            if (n <= 0) {
                if (in.read() < 0) return false;
                n = 1;
            }
            left -= n;
        }
        return true;
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICK_EXE && request != PICK_PAK) return;
        if (result != RESULT_OK || data == null || data.getData() == null) {
            if (request == PICK_EXE) {
                show(INSTRUCTIONS, true);
                pick.setText("Choose Mixed Bag EXE");
                pick.setOnClickListener(v -> choose(PICK_EXE));
            } else {
                show("The executable is ready. Select main.pak to continue.", true);
                pick.setText("Choose main.pak");
                pick.setOnClickListener(v -> choose(PICK_PAK));
            }
            return;
        }
        final boolean exe = request == PICK_EXE;
        pick.setVisibility(View.GONE);
        bar.setVisibility(View.VISIBLE);
        bar.setProgress(0);
        text.setText(exe ? "Copying the patched Mixed Bag executable…" : "Copying Mixed Bag main.pak…");

        new Thread(() -> {
            File target = new File(gameDir(), exe ? "dlc_game.exe" : "main.pak");
            String err = copyOut(data.getData(), target);
            if (err == null && exe) {
                try (InputStream in = new FileInputStream(target)) {
                    byte[] header = new byte[64];
                    if (!readFully(in, header) || header[0] != 'M' || header[1] != 'Z') {
                        target.delete();
                        err = "That file is not a valid Windows EXE. Choose the already-patched Mixed Bag executable.";
                    } else {
                        int peOffset = (header[0x3c] & 0xff) | ((header[0x3d] & 0xff) << 8)
                                | ((header[0x3e] & 0xff) << 16) | ((header[0x3f] & 0xff) << 24);
                        if (peOffset < 64 || peOffset > target.length() - 6) {
                            target.delete();
                            err = "The executable has an invalid PE header.";
                        } else {
                            try (InputStream pe = new FileInputStream(target)) {
                                if (!skipFully(pe, peOffset)) throw new java.io.IOException("Couldn't read the PE header.");
                                byte[] signature = new byte[6];
                                if (!readFully(pe, signature) || signature[0] != 'P' || signature[1] != 'E'
                                        || signature[2] != 0 || signature[3] != 0
                                        || signature[4] != 0x4c || signature[5] != 0x01) {
                                    target.delete();
                                    err = "The executable must be a 32-bit x86 Windows EXE.";
                                }
                            }
                        }
                    }
                } catch (Exception e) {
                    target.delete();
                    err = "The executable couldn't be checked: " + e.getMessage();
                }
            }
            if (err == null && !exe) {
                long copiedPakBytes = target.length();
                appendSetupLog("PAK_VALIDATION bytes=" + copiedPakBytes);
                if (copiedPakBytes < 16L * 1024L * 1024L) {
                    err = "The selected main.pak is only " + copiedPakBytes
                            + " bytes. The Mixed Bag package file should be about 113 MB. "
                            + "The previous game file was kept; please select the 113 MB main.pak.";
                    appendSetupLog("PAK_REJECTED bytes=" + copiedPakBytes);
                }
            }
            final String message = err;
            runOnUiThread(() -> {
                if (message != null) {
                    show(message + "\\n\\n" + INSTRUCTIONS, true);
                    pick.setText(exe ? "Choose Mixed Bag EXE" : "Choose main.pak");
                    pick.setOnClickListener(v -> choose(exe ? PICK_EXE : PICK_PAK));
                } else if (exe) {
                    show("Executable copied. Now choose the Mixed Bag main.pak file.", true);
                    pick.setText("Choose main.pak");
                    pick.setOnClickListener(v -> choose(PICK_PAK));
                } else if (gameReady()) {
                    startGame();
                } else {
                    show("The game files are incomplete. " + INSTRUCTIONS, true);
                }
            });
        }).start();
    }

    private String copyPictures() {
        try {
            PackageInfo pi = getPackageManager().getPackageInfo(getPackageName(), 0);
            String version = Long.toString(pi.getLongVersionCode());
            File dir = new File(getFilesDir(), "wide");
            File stamp = new File(dir, ".version");
            if (stamp.exists() && version.equals(new String(java.nio.file.Files.readAllBytes(stamp.toPath())))) return null;
            String[] bundledWide = getAssets().list("wide");
            if (bundledWide != null && bundledWide.length > 0) {
                copyAssets(getAssets(), "wide", dir);
            } else {
                dir.mkdirs(); // Wide artwork is optional in this Android package.
            }
            try (OutputStream out = new FileOutputStream(stamp)) {
                out.write(version.getBytes("UTF-8"));
            }
            return null;
        } catch (Exception e) {
            return "The app's pictures couldn't be set up: " + e.getMessage();
        }
    }

    private static void copyAssets(AssetManager manager, String path, File destination) throws Exception {
        String[] names = manager.list(path);
        if (names == null || names.length == 0) {
            File parent = destination.getParentFile();
            if (parent != null) parent.mkdirs();
            try (InputStream in = manager.open(path); OutputStream out = new FileOutputStream(destination)) {
                byte[] buf = new byte[1 << 16];
                for (int n; (n = in.read(buf)) > 0;) out.write(buf, 0, n);
            }
            return;
        }
        destination.mkdirs();
        for (String name : names) copyAssets(manager, path + "/" + name, new File(destination, name));
    }
}
