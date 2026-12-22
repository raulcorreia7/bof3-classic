package org.bof3.port;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ConfigurationInfo;
import android.content.pm.FeatureInfo;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.IOException;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Responsive dark-fantasy launcher hub for disc import, SHA-1 verification,
 * GPU capability probing, and renderer selection.
 */
public final class Launcher extends Activity {
    private static final int PICK_FOLDER = 1;
    private static final int PICK_FILES = 2;

    static final String PREFS_NAME = "bof3_classic_prefs";
    static final String PREF_RENDERER = "renderer";

    private static final String[] RENDERER_IDS = {"auto", "vulkan", "opengles", "software"};
    private static final String[] RENDERER_LABELS = {"Auto", "Vulkan", "OpenGL ES", "Software"};

    private LauncherTheme theme;
    private SharedPreferences prefs;
    private ExecutorService worker;
    private Future<?> activeTask;
    private final AtomicBoolean cancelled = new AtomicBoolean(false);

    private String selectedRenderer = "auto";
    private String gpuSummary = "";
    private boolean hasVulkan;

    private boolean busy;
    private String busyTitle = "";
    private String busyDetail = "";
    private int busyPercent;
    private String bannerMessage;
    private boolean bannerIsError;

    private ScrollView rootScroll;
    private LinearLayout contentContainer;
    private TextView statusBadge;
    private TextView statusSummary;
    private TextView tracksValue;
    private TextView sizeValue;
    private TextView gpuBadge;
    private TextView rendererHint;
    private Button[] rendererChips;
    private Button launchButton;
    private Button pickFolderButton;
    private Button pickFilesButton;
    private Button verifyButton;
    private Button replaceButton;
    private LinearLayout progressCard;
    private TextView progressHeading;
    private TextView progressDetail;
    private ProgressBar progressBar;
    private Button cancelButton;
    private LinearLayout bannerCard;
    private TextView bannerTitle;
    private TextView bannerBody;

    private int insetLeft;
    private int insetTop;
    private int insetRight;
    private int insetBottom;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        theme = new LauncherTheme(this);
        prefs = getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        selectedRenderer = normalizeRenderer(prefs.getString(PREF_RENDERER, "auto"));
        probeGpuCapabilities();
        worker = Executors.newSingleThreadExecutor();
        configureEdgeToEdge();
        Window window = getWindow();
        if (window != null) {
            window.setBackgroundDrawable(theme.pageBackground());
        }
        buildUi();
        refreshState();
    }

    @Override protected void onResume() {
        super.onResume();
        if (!busy) {
            refreshState();
        }
    }

    @Override public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        buildUi();
        refreshState();
    }

    @Override protected void onDestroy() {
        cancelled.set(true);
        if (activeTask != null) {
            activeTask.cancel(true);
            activeTask = null;
        }
        if (worker != null) {
            worker.shutdownNow();
            worker = null;
        }
        super.onDestroy();
    }

    private void probeGpuCapabilities() {
        int vulkanVersion = 0;
        FeatureInfo[] features = getPackageManager().getSystemAvailableFeatures();
        if (features != null) {
            for (FeatureInfo info : features) {
                if (info != null && PackageManager.FEATURE_VULKAN_HARDWARE_VERSION.equals(info.name)) {
                    vulkanVersion = info.version;
                    break;
                }
            }
        }
        hasVulkan = vulkanVersion >= 0x00400000;

        int glesVersion = 0;
        ActivityManager am = (ActivityManager) getSystemService(Context.ACTIVITY_SERVICE);
        if (am != null) {
            ConfigurationInfo cfg = am.getDeviceConfigurationInfo();
            if (cfg != null) {
                glesVersion = cfg.reqGlEsVersion;
            }
        }
        int glesMajor = (glesVersion >> 16) & 0xFFFF;
        int glesMinor = glesVersion & 0xFFFF;
        if (hasVulkan) {
            int vkMajor = (vulkanVersion >> 22) & 0x3FF;
            int vkMinor = (vulkanVersion >> 12) & 0x3FF;
            gpuSummary = "GPU: Vulkan " + vkMajor + "." + vkMinor
                + " · GLES " + glesMajor + "." + glesMinor;
        } else if (glesMajor > 0) {
            gpuSummary = "GPU: GLES " + glesMajor + "." + glesMinor + " (No Vulkan)";
        } else {
            gpuSummary = "GPU: Software fallback";
        }
    }

    private static String normalizeRenderer(String raw) {
        if ("vulkan".equals(raw) || "opengles".equals(raw) || "software".equals(raw)) {
            return raw;
        }
        return "auto";
    }

    private String rendererDescription(String mode) {
        if ("vulkan".equals(mode)) {
            return hasVulkan
                ? "Forces Vulkan hardware rendering."
                : "Vulkan not reported on this device; Auto or OpenGL ES is recommended.";
        }
        if ("opengles".equals(mode)) {
            return "Uses hardware OpenGL ES 2/3 rendering (great compatibility on older GPUs).";
        }
        if ("software".equals(mode)) {
            return "CPU software rasterizer. Always available, slower on high resolutions.";
        }
        return "Auto: tries Vulkan, then OpenGL ES, then Software.";
    }

    private void selectRenderer(String mode) {
        selectedRenderer = normalizeRenderer(mode);
        prefs.edit().putString(PREF_RENDERER, selectedRenderer).apply();
        refreshRendererSelection();
    }

    private void refreshRendererSelection() {
        if (rendererChips == null) {
            return;
        }
        for (int i = 0; i < RENDERER_IDS.length; i++) {
            theme.styleChip(rendererChips[i], RENDERER_IDS[i].equals(selectedRenderer));
        }
        if (rendererHint != null) {
            rendererHint.setText(rendererDescription(selectedRenderer));
        }
    }

    private void configureEdgeToEdge() {
        Window window = getWindow();
        if (window == null) {
            return;
        }
        window.addFlags(WindowManager.LayoutParams.FLAG_DRAWS_SYSTEM_BAR_BACKGROUNDS);
        window.setStatusBarColor(Color.TRANSPARENT);
        window.setNavigationBarColor(Color.TRANSPARENT);
        if (Build.VERSION.SDK_INT >= 30) {
            window.setDecorFitsSystemWindows(false);
            WindowManager.LayoutParams params = window.getAttributes();
            params.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
            window.setAttributes(params);
        } else if (Build.VERSION.SDK_INT >= 28) {
            WindowManager.LayoutParams params = window.getAttributes();
            params.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            window.setAttributes(params);
            window.getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                    | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        }
    }

    private void buildUi() {
        Configuration cfg = getResources().getConfiguration();
        boolean wide = cfg.orientation == Configuration.ORIENTATION_LANDSCAPE
            && cfg.screenWidthDp >= 600;

        rootScroll = new ScrollView(this);
        rootScroll.setFillViewport(true);
        rootScroll.setBackground(theme.pageBackground());
        rootScroll.setOnApplyWindowInsetsListener((view, insets) -> {
            if (Build.VERSION.SDK_INT >= 30) {
                android.graphics.Insets sys = insets.getInsets(
                    WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                insetLeft = sys.left;
                insetTop = sys.top;
                insetRight = sys.right;
                insetBottom = sys.bottom;
            } else {
                insetLeft = insets.getSystemWindowInsetLeft();
                insetTop = insets.getSystemWindowInsetTop();
                insetRight = insets.getSystemWindowInsetRight();
                insetBottom = insets.getSystemWindowInsetBottom();
            }
            applyContainerPadding();
            return insets;
        });

        contentContainer = new LinearLayout(this);
        contentContainer.setOrientation(LinearLayout.VERTICAL);
        contentContainer.setGravity(Gravity.CENTER_HORIZONTAL);
        applyContainerPadding();
        rootScroll.addView(contentContainer, new ScrollView.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout inner = new LinearLayout(this);
        inner.setOrientation(LinearLayout.VERTICAL);
        inner.setLayoutParams(new LinearLayout.LayoutParams(
            wide ? theme.dp(920) : ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT));
        contentContainer.addView(inner);

        inner.addView(buildHeroHeader());
        inner.addView(buildBannerCard());
        inner.addView(buildProgressCard());

        if (wide) {
            LinearLayout columns = new LinearLayout(this);
            columns.setOrientation(LinearLayout.HORIZONTAL);
            columns.setLayoutParams(new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

            LinearLayout left = new LinearLayout(this);
            left.setOrientation(LinearLayout.VERTICAL);
            LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.0f);
            leftLp.rightMargin = theme.dp(10);
            left.setLayoutParams(leftLp);
            left.addView(buildPlayCard());
            left.addView(buildRendererCard());

            LinearLayout right = new LinearLayout(this);
            right.setOrientation(LinearLayout.VERTICAL);
            LinearLayout.LayoutParams rightLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.0f);
            rightLp.leftMargin = theme.dp(10);
            right.setLayoutParams(rightLp);
            right.addView(buildDiscCard());

            columns.addView(left);
            columns.addView(right);
            inner.addView(columns);
        } else {
            inner.addView(buildPlayCard());
            inner.addView(buildRendererCard());
            inner.addView(buildDiscCard());
        }

        setContentView(rootScroll);
        rootScroll.requestApplyInsets();
    }

    private void applyContainerPadding() {
        if (contentContainer == null) {
            return;
        }
        int pad = theme.dp(20);
        contentContainer.setPadding(
            pad + insetLeft, pad + insetTop, pad + insetRight, pad + insetBottom);
    }

    private View buildHeroHeader() {
        LinearLayout header = new LinearLayout(this);
        header.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = theme.dp(14);
        header.setLayoutParams(lp);

        TextView eyebrow = theme.makeSectionTitle("PLAYSTATION 1  ·  FAITHFUL 1:1 PORT");
        header.addView(eyebrow);

        TextView title = new TextView(this);
        title.setText(getApplicationInfo().loadLabel(getPackageManager()));
        title.setTextColor(LauncherTheme.TEXT_PRIMARY);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 28);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        header.addView(title);

        LinearLayout badges = new LinearLayout(this);
        badges.setOrientation(LinearLayout.HORIZONTAL);
        badges.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams badgeRowLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        badgeRowLp.topMargin = theme.dp(8);
        badges.setLayoutParams(badgeRowLp);

        gpuBadge = new TextView(this);
        gpuBadge.setText(gpuSummary);
        gpuBadge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        gpuBadge.setTypeface(Typeface.DEFAULT_BOLD);
        gpuBadge.setTextColor(hasVulkan ? LauncherTheme.OK_EMERALD : LauncherTheme.ACCENT_AZURE);
        gpuBadge.setBackground(LauncherTheme.roundedRect(
            hasVulkan ? LauncherTheme.OK_BG : LauncherTheme.AZURE_BG,
            hasVulkan ? LauncherTheme.OK_EMERALD : LauncherTheme.ACCENT_AZURE,
            theme.dp(1), theme.dp(12)));
        gpuBadge.setPadding(theme.dp(10), theme.dp(4), theme.dp(10), theme.dp(4));
        badges.addView(gpuBadge);
        header.addView(badges);
        return header;
    }

    private View buildBannerCard() {
        bannerCard = theme.makeCard(LauncherTheme.AZURE_BG, LauncherTheme.ACCENT_AZURE, 14);
        bannerTitle = new TextView(this);
        bannerTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        bannerTitle.setTypeface(Typeface.DEFAULT_BOLD);
        bannerCard.addView(bannerTitle);

        bannerBody = new TextView(this);
        bannerBody.setTextColor(LauncherTheme.TEXT_PRIMARY);
        bannerBody.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        LinearLayout.LayoutParams bodyLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        bodyLp.topMargin = theme.dp(4);
        bannerBody.setLayoutParams(bodyLp);
        bannerCard.addView(bannerBody);
        bannerCard.setVisibility(View.GONE);
        return bannerCard;
    }

    private View buildProgressCard() {
        progressCard = theme.makeCard(LauncherTheme.CARD_ELEVATED, LauncherTheme.ACCENT_GOLD, 16);
        progressHeading = new TextView(this);
        progressHeading.setTextColor(LauncherTheme.TEXT_PRIMARY);
        progressHeading.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        progressHeading.setTypeface(Typeface.DEFAULT_BOLD);
        progressCard.addView(progressHeading);

        progressDetail = new TextView(this);
        progressDetail.setTextColor(LauncherTheme.TEXT_SECONDARY);
        progressDetail.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        LinearLayout.LayoutParams detailLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        detailLp.topMargin = theme.dp(6);
        progressDetail.setLayoutParams(detailLp);
        progressCard.addView(progressDetail);

        progressBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progressBar.setMax(1000);
        progressBar.setProgressDrawable(theme.makeProgressDrawable());
        LinearLayout.LayoutParams barLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, theme.dp(10));
        barLp.topMargin = theme.dp(12);
        barLp.bottomMargin = theme.dp(12);
        progressBar.setLayoutParams(barLp);
        progressCard.addView(progressBar);

        cancelButton = theme.makeSecondaryButton("Cancel", v -> cancelActiveTask());
        progressCard.addView(cancelButton, theme.matchButtonLp(42, 0));
        progressCard.setVisibility(View.GONE);
        return progressCard;
    }

    private View buildPlayCard() {
        LinearLayout card = theme.makeCard(LauncherTheme.CARD_BG, LauncherTheme.CARD_BORDER, 18);

        LinearLayout topRow = new LinearLayout(this);
        topRow.setOrientation(LinearLayout.HORIZONTAL);
        topRow.setGravity(Gravity.CENTER_VERTICAL);

        TextView label = theme.makeSectionTitle("GAME STATUS");
        topRow.addView(label, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.0f));

        statusBadge = new TextView(this);
        statusBadge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.0f);
        statusBadge.setTypeface(Typeface.DEFAULT_BOLD);
        statusBadge.setPadding(theme.dp(10), theme.dp(4), theme.dp(10), theme.dp(4));
        topRow.addView(statusBadge);
        card.addView(topRow);

        statusSummary = new TextView(this);
        statusSummary.setTextColor(LauncherTheme.TEXT_PRIMARY);
        statusSummary.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.0f);
        LinearLayout.LayoutParams sumLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        sumLp.topMargin = theme.dp(8);
        sumLp.bottomMargin = theme.dp(12);
        statusSummary.setLayoutParams(sumLp);
        card.addView(statusSummary);

        LinearLayout stats = new LinearLayout(this);
        stats.setOrientation(LinearLayout.HORIZONTAL);
        tracksValue = addStatTile(stats, "TRACKS", true);
        sizeValue = addStatTile(stats, "INSTALLED", false);
        card.addView(stats);

        launchButton = theme.makePrimaryButton("Play Breath of Fire III", v -> launchGame());
        card.addView(launchButton, theme.matchButtonLp(52, 16));
        return card;
    }

    private TextView addStatTile(LinearLayout parent, String label, boolean rightMargin) {
        LinearLayout tile = new LinearLayout(this);
        tile.setOrientation(LinearLayout.VERTICAL);
        tile.setBackground(LauncherTheme.roundedRect(
            LauncherTheme.PROGRESS_TRACK, LauncherTheme.CARD_BORDER, theme.dp(1), theme.dp(10)));
        int pad = theme.dp(10);
        tile.setPadding(pad, pad, pad, pad);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.0f);
        if (rightMargin) {
            lp.rightMargin = theme.dp(8);
        }
        tile.setLayoutParams(lp);

        TextView caption = new TextView(this);
        caption.setText(label);
        caption.setTextColor(LauncherTheme.TEXT_SECONDARY);
        caption.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.0f);
        caption.setTypeface(Typeface.DEFAULT_BOLD);
        tile.addView(caption);

        TextView val = new TextView(this);
        val.setTextColor(LauncherTheme.TEXT_PRIMARY);
        val.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.0f);
        val.setTypeface(Typeface.DEFAULT_BOLD);
        tile.addView(val);
        parent.addView(tile);
        return val;
    }

    private View buildRendererCard() {
        LinearLayout card = theme.makeCard(LauncherTheme.CARD_BG, LauncherTheme.CARD_BORDER, 18);
        card.addView(theme.makeSectionTitle("RENDERER"));

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rowLp.topMargin = theme.dp(10);
        row.setLayoutParams(rowLp);

        rendererChips = new Button[RENDERER_IDS.length];
        for (int i = 0; i < RENDERER_IDS.length; i++) {
            final String mode = RENDERER_IDS[i];
            Button chip = theme.makeChipButton(RENDERER_LABELS[i], v -> selectRenderer(mode));
            int marginRight = (i + 1 < RENDERER_IDS.length) ? 6 : 0;
            row.addView(chip, theme.weightedButtonLp(40, marginRight));
            rendererChips[i] = chip;
        }
        card.addView(row);

        rendererHint = new TextView(this);
        rendererHint.setTextColor(LauncherTheme.TEXT_SECONDARY);
        rendererHint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.0f);
        LinearLayout.LayoutParams hintLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        hintLp.topMargin = theme.dp(10);
        rendererHint.setLayoutParams(hintLp);
        card.addView(rendererHint);
        refreshRendererSelection();
        return card;
    }

    private View buildDiscCard() {
        LinearLayout card = theme.makeCard(LauncherTheme.CARD_BG, LauncherTheme.CARD_BORDER, 18);
        card.addView(theme.makeSectionTitle("DISC IMAGE (US REDUMP CUE + BIN)"));

        TextView note = new TextView(this);
        note.setText("Import copies and SHA-1 verifies ~" + Disc.formatMb(Disc.totalBytes())
            + " into private app storage. Folder selection scans one level of subfolders.");
        note.setTextColor(LauncherTheme.TEXT_SECONDARY);
        note.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        LinearLayout.LayoutParams noteLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        noteLp.topMargin = theme.dp(8);
        noteLp.bottomMargin = theme.dp(12);
        note.setLayoutParams(noteLp);
        card.addView(note);

        LinearLayout pickRow = new LinearLayout(this);
        pickRow.setOrientation(LinearLayout.HORIZONTAL);
        pickFolderButton = theme.makeSecondaryButton("Select Folder", v -> startFolderPicker());
        pickFilesButton = theme.makeSecondaryButton("Select Files", v -> startFilesPicker());
        pickRow.addView(pickFolderButton, theme.weightedButtonLp(46, 8));
        pickRow.addView(pickFilesButton, theme.weightedButtonLp(46, 0));
        card.addView(pickRow);

        verifyButton = theme.makeSecondaryButton("Verify Disc (SHA-1)", v -> startVerifyInstalled());
        replaceButton = theme.makeSecondaryButton("Replace Disc Folder", v -> startFolderPicker());
        card.addView(verifyButton, theme.matchButtonLp(44, 10));
        card.addView(replaceButton, theme.matchButtonLp(44, 8));
        return card;
    }

    private void refreshState() {
        Disc.Status disc = Disc.inspect(getFilesDir());
        tracksValue.setText(disc.presentTracks + "/" + disc.totalTracks);
        sizeValue.setText(Disc.formatMb(disc.installedBytes));
        statusSummary.setText(disc.summary);

        if (disc.installed) {
            statusBadge.setText("READY");
            statusBadge.setTextColor(LauncherTheme.OK_EMERALD);
            statusBadge.setBackground(LauncherTheme.roundedRect(
                LauncherTheme.OK_BG, LauncherTheme.OK_EMERALD, theme.dp(1), theme.dp(10)));
        } else if (disc.presentTracks > 0) {
            statusBadge.setText("INCOMPLETE");
            statusBadge.setTextColor(LauncherTheme.ERR_CRIMSON);
            statusBadge.setBackground(LauncherTheme.roundedRect(
                LauncherTheme.ERR_BG, LauncherTheme.ERR_CRIMSON, theme.dp(1), theme.dp(10)));
        } else {
            statusBadge.setText("DISC NEEDED");
            statusBadge.setTextColor(LauncherTheme.WARN_AMBER);
            statusBadge.setBackground(LauncherTheme.roundedRect(
                LauncherTheme.WARN_BG, LauncherTheme.WARN_AMBER, theme.dp(1), theme.dp(10)));
        }

        if (bannerMessage != null && !busy) {
            bannerCard.setVisibility(View.VISIBLE);
            bannerCard.setBackground(LauncherTheme.roundedRect(
                bannerIsError ? LauncherTheme.ERR_BG : LauncherTheme.OK_BANNER_BG,
                bannerIsError ? LauncherTheme.ERR_CRIMSON : LauncherTheme.OK_EMERALD,
                theme.dp(1), theme.dp(12)));
            bannerTitle.setText(bannerIsError ? "Action Required" : "Complete");
            bannerTitle.setTextColor(
                bannerIsError ? LauncherTheme.ERR_CRIMSON : LauncherTheme.OK_EMERALD);
            bannerBody.setText(bannerMessage);
        } else {
            bannerCard.setVisibility(View.GONE);
        }

        if (busy) {
            progressCard.setVisibility(View.VISIBLE);
            progressHeading.setText(busyTitle);
            progressDetail.setText(busyDetail);
            progressBar.setProgress(busyPercent);
            cancelButton.setEnabled(!cancelled.get());
        } else {
            progressCard.setVisibility(View.GONE);
        }

        LauncherTheme.setButtonEnabled(launchButton, !busy && disc.installed);
        LauncherTheme.setButtonEnabled(pickFolderButton, !busy);
        LauncherTheme.setButtonEnabled(pickFilesButton, !busy);
        LauncherTheme.setButtonEnabled(verifyButton, !busy && disc.presentTracks > 0);
        LauncherTheme.setButtonEnabled(replaceButton, !busy);
        if (rendererChips != null) {
            for (Button chip : rendererChips) {
                LauncherTheme.setButtonEnabled(chip, !busy);
            }
        }
        refreshRendererSelection();
    }

    private void launchGame() {
        if (busy || !Disc.inspect(getFilesDir()).installed) {
            return;
        }
        Intent intent = new Intent(this, Game.class);
        intent.addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP);
        intent.putExtra(Game.EXTRA_RENDERER, selectedRenderer);
        startActivity(intent);
    }

    private void startFolderPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        intent.putExtra(Intent.EXTRA_LOCAL_ONLY, true);
        startActivityForResult(intent, PICK_FOLDER);
    }

    private void startFilesPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        intent.putExtra(Intent.EXTRA_LOCAL_ONLY, true);
        startActivityForResult(intent, PICK_FILES);
    }

    private void cancelActiveTask() {
        cancelled.set(true);
        if (activeTask != null) {
            activeTask.cancel(true);
        }
        busyDetail = "Cancelling and cleaning up staging files...";
        refreshState();
    }

    private void startVerifyInstalled() {
        if (busy) {
            return;
        }
        beginTask("Verifying installed disc...");
        activeTask = worker.submit(() -> {
            try {
                Disc.verifyInstalled(getFilesDir(), progressReporter("Verifying"));
                finishTask("All " + DiscIndex.TRACKS.length
                    + " Redump US tracks passed exact size and SHA-1 checks.", false);
            } catch (IOException | RuntimeException e) {
                finishTask(friendlyError("Disc verification failed", e), true);
            }
        });
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null || busy) {
            return;
        }
        if (request == PICK_FOLDER && data.getData() != null) {
            Uri tree = data.getData();
            beginTask("Importing and verifying disc...");
            activeTask = worker.submit(() -> {
                try {
                    SafDiscSource.installFromTree(
                        getFilesDir(), getContentResolver(), tree, progressReporter("Verifying"));
                    finishTask("Disc imported and verified (" + Disc.formatMb(Disc.totalBytes())
                        + "). Ready to play.", false);
                } catch (IOException | RuntimeException e) {
                    finishTask(friendlyError("Could not import the disc folder", e), true);
                }
            });
        } else if (request == PICK_FILES) {
            List<Uri> uris = SafDiscSource.extractSelectedUris(data);
            if (uris.isEmpty()) {
                return;
            }
            beginTask("Importing selected CUE + BIN files...");
            activeTask = worker.submit(() -> {
                try {
                    SafDiscSource.installFromFiles(
                        getFilesDir(), getContentResolver(), uris, progressReporter("Verifying"));
                    finishTask("Selected tracks imported and verified. Ready to play.", false);
                } catch (IOException | RuntimeException e) {
                    finishTask(friendlyError("Could not import the selected files", e), true);
                }
            });
        }
    }

    private void beginTask(String title) {
        busy = true;
        busyTitle = title;
        busyDetail = "Preparing tracks...";
        busyPercent = 0;
        bannerMessage = null;
        bannerIsError = false;
        cancelled.set(false);
        refreshState();
    }

    private void finishTask(String message, boolean isError) {
        runOnUiThread(() -> {
            if (isDestroyed() || isFinishing()) {
                return;
            }
            busy = false;
            activeTask = null;
            bannerMessage = message;
            bannerIsError = isError;
            refreshState();
        });
    }

    private Disc.Progress progressReporter(String verb) {
        return new Disc.Progress() {
            @Override
            public void onProgress(int trackIndex, int trackCount, String trackName,
                                   long bytesDone, long totalBytes) {
                int permille = totalBytes > 0L
                    ? (int) Math.min(1000L, Math.max(0L, (bytesDone * 1000L) / totalBytes))
                    : 0;
                int pct = permille / 10;
                String detail = verb + " track " + trackIndex + "/" + trackCount + " · "
                    + trackName + "\n" + Disc.formatMb(bytesDone) + " / "
                    + Disc.formatMb(totalBytes) + " (" + pct + "%)";
                runOnUiThread(() -> {
                    if (isDestroyed() || isFinishing() || !busy) {
                        return;
                    }
                    busyPercent = permille;
                    busyDetail = detail;
                    progressBar.setProgress(permille);
                    progressDetail.setText(detail);
                });
            }

            @Override
            public boolean isCancelled() {
                return cancelled.get();
            }
        };
    }

    private static String friendlyError(String prefix, Throwable e) {
        String msg = e.getMessage();
        if (msg == null || msg.trim().isEmpty()) {
            return prefix + ". Please try again.";
        }
        if (msg.contains("cancelled")) {
            return "Operation cancelled. Any previously installed disc remains intact.";
        }
        return prefix + ": " + msg;
    }
}
