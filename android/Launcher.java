package org.bof3.port;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.ProgressBar;
import android.widget.TextView;

import org.bof3.port.classic.R;

import java.io.IOException;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.atomic.AtomicBoolean;

/** Declarative launcher hub backed by {@link NativeDisc} and Material XML layouts. */
public final class Launcher extends Activity {
    private static final int PICK_FOLDER = 1, PICK_FILES = 2;
    private static final String PREFS_NAME = "bof3_classic_prefs", PREF_RENDERER = "renderer";
    private static final String[] RENDERERS = {"vulkan", "opengles", "auto", "software"};

    private SharedPreferences prefs;
    private ExecutorService worker;
    private Future<?> activeTask;
    private final AtomicBoolean cancelled = new AtomicBoolean(false);
    private String selectedRenderer = "auto", gpuVulkanLabel, bannerMessage;
    private boolean busy, bannerIsError;
    private String busyTitle = "", busyDetail = "";
    private int busyPercent;

    private TextView statusBadge, statusSummary, formatValue, tracksValue, sizeValue;
    private TextView gpuBadge, rendererHint, discDesc, progressHeading, progressDetail;
    private TextView bannerTitle, bannerBody;
    private Button launchButton, pickFolderButton, pickFilesButton, verifyButton, replaceButton, cancelButton;
    private Button[] rendererButtons;
    private View discCard, maintRow, progressCard, bannerCard;
    private ProgressBar progressBar;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        prefs = getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        probeVulkan();
        String stored = prefs.getString(PREF_RENDERER, null);
        selectedRenderer = stored != null ? NativeDisc.sanitizeRenderer(stored)
                                          : NativeDisc.defaultRenderer(gpuVulkanLabel != null);
        worker = Executors.newSingleThreadExecutor();
        configureEdgeToEdge();
        setContentView(R.layout.activity_launcher);
        bindViews();
        refreshState();
    }

    @Override protected void onResume() {
        super.onResume();
        if (!busy) refreshState();
    }

    @Override protected void onDestroy() {
        cancelled.set(true);
        if (activeTask != null) activeTask.cancel(true);
        if (worker != null) worker.shutdownNow();
        super.onDestroy();
    }

    private void bindViews() {
        statusBadge = findViewById(R.id.status_badge); statusSummary = findViewById(R.id.status_summary);
        formatValue = findViewById(R.id.format_value); tracksValue = findViewById(R.id.tracks_value);
        sizeValue = findViewById(R.id.size_value); gpuBadge = findViewById(R.id.gpu_badge);
        rendererHint = findViewById(R.id.renderer_hint); discDesc = findViewById(R.id.disc_desc);
        discCard = findViewById(R.id.disc_card); maintRow = findViewById(R.id.maint_row);
        progressCard = findViewById(R.id.progress_card); progressHeading = findViewById(R.id.progress_heading);
        progressDetail = findViewById(R.id.progress_detail); progressBar = findViewById(R.id.progress_bar);
        bannerCard = findViewById(R.id.banner_card); bannerTitle = findViewById(R.id.banner_title);
        bannerBody = findViewById(R.id.banner_body);
        launchButton = findViewById(R.id.btn_launch); launchButton.setOnClickListener(v -> launchGame());
        pickFolderButton = findViewById(R.id.btn_pick_folder); pickFolderButton.setOnClickListener(v -> startFolderPicker());
        pickFilesButton = findViewById(R.id.btn_pick_files); pickFilesButton.setOnClickListener(v -> startFilesPicker(false));
        verifyButton = findViewById(R.id.btn_verify); verifyButton.setOnClickListener(v -> startVerify());
        replaceButton = findViewById(R.id.btn_replace); replaceButton.setOnClickListener(v -> startFolderPicker());
        cancelButton = findViewById(R.id.btn_cancel); cancelButton.setOnClickListener(v -> cancelTask());
        rendererButtons = new Button[] {
            findViewById(R.id.btn_renderer_vulkan), findViewById(R.id.btn_renderer_opengles),
            findViewById(R.id.btn_renderer_auto), findViewById(R.id.btn_renderer_software)};
        for (int i = 0; i < RENDERERS.length; i++) {
            final String mode = RENDERERS[i];
            rendererButtons[i].setOnClickListener(v -> selectRenderer(mode));
        }
        View scroll = findViewById(R.id.root_scroll);
        View container = findViewById(R.id.content_container);
        int basePad = getResources().getDimensionPixelSize(R.dimen.page_pad);
        scroll.setOnApplyWindowInsetsListener((v, insets) -> {
            if (Build.VERSION.SDK_INT >= 30) {
                android.graphics.Insets sys = insets.getInsets(
                    WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                container.setPadding(basePad + sys.left, basePad + sys.top, basePad + sys.right, basePad + sys.bottom);
            } else {
                container.setPadding(basePad + insets.getSystemWindowInsetLeft(),
                    basePad + insets.getSystemWindowInsetTop(),
                    basePad + insets.getSystemWindowInsetRight(),
                    basePad + insets.getSystemWindowInsetBottom());
            }
            return insets;
        });
        scroll.requestApplyInsets();
    }

    private void configureEdgeToEdge() {
        Window w = getWindow();
        if (w == null) return;
        w.addFlags(WindowManager.LayoutParams.FLAG_DRAWS_SYSTEM_BAR_BACKGROUNDS);
        w.setStatusBarColor(Color.TRANSPARENT); w.setNavigationBarColor(Color.TRANSPARENT);
        if (Build.VERSION.SDK_INT >= 30) {
            w.setDecorFitsSystemWindows(false);
            WindowManager.LayoutParams lp = w.getAttributes();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
            w.setAttributes(lp);
        } else if (Build.VERSION.SDK_INT >= 28) {
            WindowManager.LayoutParams lp = w.getAttributes();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            w.setAttributes(lp);
            w.getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        }
    }

    private void probeVulkan() {
        PackageManager pm = getPackageManager();
        if (pm == null || Build.VERSION.SDK_INT < 24) return;
        if (pm.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, 0x00403000)) gpuVulkanLabel = "Vulkan 1.3";
        else if (pm.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, 0x00402000)) gpuVulkanLabel = "Vulkan 1.2";
        else if (pm.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, 0x00401000)) gpuVulkanLabel = "Vulkan 1.1";
        else if (pm.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, 0x00400000)) gpuVulkanLabel = "Vulkan 1.0";
        else if (pm.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_LEVEL)) gpuVulkanLabel = "Vulkan";
    }

    private void selectRenderer(String mode) {
        selectedRenderer = NativeDisc.sanitizeRenderer(mode);
        prefs.edit().putString(PREF_RENDERER, selectedRenderer).apply();
        refreshRendererCard();
    }

    private NativeDisc.Status safeInspect() {
        try { return NativeDisc.inspect(getFilesDir()); }
        catch (IOException | RuntimeException e) {
            return new NativeDisc.Status(false, false, 0, 3, 0, 0, 0L, 0L, "None", "", "Unable to inspect disc.");
        }
    }

    private void refreshState() {
        NativeDisc.Status disc = safeInspect();
        formatValue.setText(disc.installed ? disc.formatLabel : getString(R.string.stat_none));
        tracksValue.setText(disc.presentTracks + "/" + disc.totalTracks);
        sizeValue.setText(NativeDisc.formatMb(disc.installed ? disc.installedBytes : disc.expectedBytes));
        statusSummary.setText(disc.summary);
        int badgeText = disc.redumpExact ? R.string.badge_redump_verified
            : disc.installed ? R.string.badge_disc_ready
            : disc.presentTracks > 0 ? R.string.badge_check_needed : R.string.badge_setup_needed;
        statusBadge.setText(badgeText);
        statusBadge.setTextColor(getColor(disc.installed ? R.color.ok_emerald
            : disc.presentTracks > 0 ? R.color.warn_amber : R.color.accent_azure));
        statusBadge.setBackgroundResource(disc.installed ? R.drawable.bg_badge_ok
            : disc.presentTracks > 0 ? R.drawable.bg_badge_warn : R.drawable.bg_badge_info);
        discDesc.setText(disc.installed
            ? getString(R.string.disc_desc_installed, disc.formatLabel, disc.primaryName)
            : getString(R.string.disc_desc_empty));
        discCard.setBackgroundResource(disc.installed ? R.drawable.bg_card : R.drawable.bg_card_elevated);
        launchButton.setText(disc.installed ? R.string.play_cta : R.string.play_cta_disabled);
        setEnabled(launchButton, disc.installed && !busy);
        setEnabled(pickFolderButton, !busy); setEnabled(pickFilesButton, !busy);
        setEnabled(verifyButton, disc.presentTracks > 0 && !busy);
        setEnabled(replaceButton, disc.presentTracks > 0 && !busy);
        maintRow.setVisibility(disc.presentTracks > 0 ? View.VISIBLE : View.GONE);
        refreshRendererCard();
        progressCard.setVisibility(busy ? View.VISIBLE : View.GONE);
        if (busy) {
            progressHeading.setText(busyTitle); progressDetail.setText(busyDetail);
            progressBar.setProgress(busyPercent); setEnabled(cancelButton, !cancelled.get());
        }
        bannerCard.setVisibility(bannerMessage == null || bannerMessage.isEmpty() ? View.GONE : View.VISIBLE);
        if (bannerMessage != null && !bannerMessage.isEmpty()) {
            bannerCard.setBackgroundResource(bannerIsError ? R.drawable.bg_banner_err : R.drawable.bg_banner_ok);
            bannerTitle.setText(bannerIsError ? R.string.banner_error_title : R.string.banner_ok_title);
            bannerTitle.setTextColor(getColor(bannerIsError ? R.color.err_crimson : R.color.ok_emerald));
            bannerBody.setText(bannerMessage);
        }
    }

    private void refreshRendererCard() {
        boolean hasVk = gpuVulkanLabel != null;
        gpuBadge.setText(hasVk ? getString(R.string.gpu_vulkan_ready, gpuVulkanLabel.toUpperCase(Locale.ROOT))
                               : getString(R.string.gpu_no_vulkan));
        gpuBadge.setTextColor(getColor(hasVk ? R.color.ok_emerald : R.color.warn_amber));
        gpuBadge.setBackgroundResource(hasVk ? R.drawable.bg_badge_ok : R.drawable.bg_badge_warn);
        for (int i = 0; i < RENDERERS.length; i++) {
            boolean sel = RENDERERS[i].equals(selectedRenderer);
            rendererButtons[i].setBackgroundResource(sel ? R.drawable.btn_pill_selected : R.drawable.btn_pill);
            rendererButtons[i].setTextColor(getColor(sel ? R.color.text_on_gold : R.color.text_primary));
            setEnabled(rendererButtons[i], !busy);
        }
        int hint = "vulkan".equals(selectedRenderer)
            ? (hasVk ? R.string.hint_vulkan_ok : R.string.hint_vulkan_missing)
            : "opengles".equals(selectedRenderer) ? R.string.hint_opengles
            : "software".equals(selectedRenderer) ? R.string.hint_software : R.string.hint_auto;
        rendererHint.setText(hint);
    }

    private static void setEnabled(Button btn, boolean enabled) {
        btn.setEnabled(enabled); btn.setAlpha(enabled ? 1.0f : 0.58f);
    }

    private void launchGame() {
        if (busy || !safeInspect().installed) return;
        Intent intent = new Intent(this, Game.class);
        intent.addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP);
        intent.putExtra(Game.EXTRA_RENDERER, selectedRenderer);
        startActivity(intent);
    }

    private void startFolderPicker() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            .putExtra(Intent.EXTRA_LOCAL_ONLY, true);
        try { startActivityForResult(i, PICK_FOLDER); }
        catch (ActivityNotFoundException e) { startFilesPicker(true); }
    }

    private void startFilesPicker(boolean fromFallback) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
            .setType("*/*").addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true).putExtra(Intent.EXTRA_LOCAL_ONLY, true);
        try {
            startActivityForResult(i, PICK_FILES);
            if (fromFallback) { bannerMessage = getString(R.string.err_folder_fallback); bannerIsError = false; refreshState(); }
        } catch (ActivityNotFoundException e) {
            bannerMessage = getString(R.string.err_no_picker); bannerIsError = true; refreshState();
        }
    }

    private void cancelTask() {
        cancelled.set(true);
        if (activeTask != null) activeTask.cancel(true);
        busyDetail = getString(R.string.progress_cancelling);
        refreshState();
    }

    private void runTask(int titleRes, int verbRes, TaskBody body) {
        busy = true; busyTitle = getString(titleRes); busyDetail = getString(R.string.progress_preparing);
        busyPercent = 0; bannerMessage = null; bannerIsError = false; cancelled.set(false);
        refreshState();
        String verb = getString(verbRes);
        NativeDisc.Progress progress = new NativeDisc.Progress() {
            @Override public void onProgress(int idx, int cnt, String name, long done, long total) {
                int pct = total > 0L ? (int) Math.min(1000L, Math.max(0L, (done * 1000L) / total)) : 0;
                String d = verb + " " + idx + "/" + cnt + " · " + name + "\n" + NativeDisc.formatMb(done)
                    + (total > 0L ? " / " + NativeDisc.formatMb(total) + " (" + (pct / 10) + "%)" : "");
                runOnUiThread(() -> {
                    if (isDestroyed() || isFinishing() || !busy) return;
                    busyPercent = pct; busyDetail = d;
                    progressBar.setIndeterminate(total <= 0L); progressBar.setProgress(pct);
                    progressDetail.setText(d);
                });
            }
            @Override public boolean isCancelled() { return cancelled.get(); }
        };
        activeTask = worker.submit(() -> {
            try { finishTask(body.run(progress), false); }
            catch (IOException | RuntimeException e) {
                String msg = e.getMessage();
                finishTask(msg != null && msg.contains("cancelled") ? getString(R.string.err_cancelled)
                    : (msg == null || msg.trim().isEmpty() ? "Operation failed." : msg), true);
            }
        });
    }

    private void startVerify() {
        if (busy) return;
        runTask(R.string.task_verifying, R.string.verb_verifying, p -> {
            NativeDisc.Status s = NativeDisc.verify(getFilesDir(), p);
            return s.redumpExact ? "All " + s.totalTracks + " Redump US tracks passed SHA-1 checks."
                : "Verified " + s.primaryName + " (" + NativeDisc.formatMb(s.installedBytes) + ").";
        });
    }

    @Override protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (res != RESULT_OK || data == null || busy) return;
        if (req == PICK_FOLDER && data.getData() != null) {
            Uri tree = data.getData();
            runTask(R.string.task_importing_folder, R.string.verb_importing,
                p -> importMsg(SafPicker.importTree(getFilesDir(), getContentResolver(), tree, p)));
        } else if (req == PICK_FILES) {
            List<Uri> uris = SafPicker.extractUris(data);
            if (!uris.isEmpty()) runTask(R.string.task_importing_files, R.string.verb_importing,
                p -> importMsg(SafPicker.importFiles(getFilesDir(), getContentResolver(), uris, p)));
        }
    }

    private static String importMsg(NativeDisc.Status s) {
        return s.redumpExact ? "Redump US disc imported and SHA-1 verified (" + NativeDisc.formatMb(s.installedBytes) + ")."
            : s.formatLabel + " disc imported (" + s.primaryName + ", " + NativeDisc.formatMb(s.installedBytes) + ").";
    }

    private void finishTask(String msg, boolean err) {
        runOnUiThread(() -> {
            if (isDestroyed() || isFinishing()) return;
            busy = false; activeTask = null; bannerMessage = msg; bannerIsError = err; refreshState();
        });
    }

    private interface TaskBody { String run(NativeDisc.Progress p) throws IOException; }
}
