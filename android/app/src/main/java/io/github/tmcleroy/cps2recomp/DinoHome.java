// SPDX-License-Identifier: GPL-3.0-only
package io.github.tmcleroy.cps2recomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.*;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.os.Bundle;
import android.text.InputType;
import android.util.TypedValue;
import android.view.*;
import android.view.inputmethod.EditorInfo;
import android.widget.*;
import java.io.File;
import java.nio.file.Files;

// The Chinese single-game entry point is selected only by the bundled build.
public final class DinoHome extends Activity {
    private static final Class<?>[] SLOTS = { GameActivity.Slot0.class, GameActivity.Slot1.class,
            GameActivity.Slot2.class, GameActivity.Slot3.class };
    private static final int PLAY = 42, GOLD = 0xffffce55, WHITE = 0xfffff5df, INK = 0xff11182a;
    private File game, rom;
    private SharedPreferences prefs;
    private TextView status, rosterButton, solo, host, join;
    private boolean roster, running;
    private float unit;

    private int dp(float n) { return Math.round(n * unit); }

    @Override protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        prefs = getSharedPreferences("dino-mobile", MODE_PRIVATE);
        roster = prefs.getBoolean("roster", true);
        android.util.DisplayMetrics screen = getResources().getDisplayMetrics();
        unit = Math.min(screen.heightPixels / 358f, screen.widthPixels / 640f);
        FrameLayout stage = new FrameLayout(this);
        stage.addView(new Skyline(), -1, -1);
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER);
        row.setPadding(dp(40), dp(8), dp(40), dp(8));
        stage.addView(row, -1, -1);
        LinearLayout left = column(row, 1.12f);
        LinearLayout right = column(row, 1f);
        TextView series = text("街 机 经 典    /    移 动 版", 13, GOLD);
        left.addView(series);
        TextView title = text("恐龙快打", 54, WHITE);
        title.setTypeface(Typeface.DEFAULT_BOLD, Typeface.BOLD_ITALIC);
        title.setShadowLayer(dp(1), dp(3), dp(4), 0xffaf452f);
        left.addView(title);
        rosterButton = button("", 0xff233856, WHITE, v -> {
            roster = !roster;
            prefs.edit().putBoolean("roster", roster).apply();
            showRoster();
        });
        left.addView(rosterButton, new LinearLayout.LayoutParams(dp(242), dp(47)));
        showRoster();
        TextView hint = text("进入游戏后点「开始」加入\n点「菜单」可暂停或存档", 13, WHITE);
        hint.setPadding(0, dp(14), 0, 0);
        hint.setShadowLayer(dp(2), 0, dp(1), INK);
        left.addView(hint);
        solo = button("单人游戏", GOLD, INK, v -> play(0, ""));
        host = button("创建房间", 0xff64e2ce, INK, v -> chooseSize());
        join = button("加入房间", 0xff283957, WHITE, v -> enterCode());
        for (TextView btn : new TextView[]{solo, host, join}) {
            LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(dp(228), dp(54));
            params.setMargins(0, dp(5), 0, dp(5));
            right.addView(btn, params);
        }
        status = text("", 13, WHITE);
        status.setGravity(Gravity.CENTER);
        right.addView(status, new LinearLayout.LayoutParams(dp(248), dp(45)));
        setContentView(stage);
        prepare();
    }

    private LinearLayout column(LinearLayout parent, float weight) {
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setGravity(Gravity.CENTER_VERTICAL | (weight == 1f ? Gravity.CENTER_HORIZONTAL : Gravity.START));
        parent.addView(col, new LinearLayout.LayoutParams(0, -1, weight));
        return col;
    }

    private TextView text(String s, int size, int color) {
        TextView label = new TextView(this);
        label.setText(s);
        label.setTextSize(TypedValue.COMPLEX_UNIT_PX, dp(size));
        label.setTextColor(color);
        return label;
    }

    private GradientDrawable box(int color) {
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(color);
        bg.setCornerRadius(dp(9));
        bg.setStroke(Math.max(1, dp(1)), 0x38ffffff);
        return bg;
    }

    private TextView button(String s, int background, int color, View.OnClickListener action) {
        TextView b = text(s, s.isEmpty() ? 15 : 19, color);
        b.setGravity(Gravity.CENTER);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setSingleLine(true);
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_pressed}, box(0xffd37c43));
        states.addState(new int[]{android.R.attr.state_focused}, box(0xffd37c43));
        states.addState(new int[0], box(background));
        b.setBackground(states);
        b.setFocusable(true);
        b.setOnClickListener(action);
        return b;
    }

    private void showRoster() {
        rosterButton.setText(roster ? "双截龙阵容  ·  12 人  ⇄" : "原版阵容  ·  4 人  ⇄");
        rosterButton.setContentDescription(rosterButton.getText() + "，点击切换阵容");
    }

    private void enabled(boolean ready) {
        for (TextView b : new TextView[]{solo, host, join, rosterButton}) {
            b.setEnabled(ready);
            b.setAlpha(ready ? 1f : .55f);
        }
        status.setText(ready ? "联机时每台设备控制一名玩家" : "正在准备游戏数据…");
    }

    private void prepare() {
        enabled(false);
        new Thread(() -> {
            try {
                File storage = getExternalFilesDir(null);
                File folder = new File(storage == null ? getFilesDir() : storage,
                        "CPS-2 Recomp/Games/Cadillacs and Dinosaurs");
                Files.createDirectories(new File(folder, "saves").toPath());
                Files.createDirectories(new File(folder, "logs").toPath());
                File data = DinoBundle.prepare(getFilesDir(), name -> getAssets().open(name));
                runOnUiThread(() -> {
                    if (isFinishing() || isDestroyed()) return;
                    game = folder;
                    rom = data;
                    enabled(!running);
                });
            } catch (Exception e) {
                android.util.Log.e("Dino", "prepare", e);
                runOnUiThread(() -> {
                    if (isFinishing() || isDestroyed()) return;
                    status.setText("游戏数据准备失败");
                    dialog("无法准备游戏数据").setMessage("请检查手机剩余空间，或重新安装完整的中文一体包。")
                            .setPositiveButton("重试", (d, i) -> prepare()).setNegativeButton("退出", (d,i) -> finish())
                            .setCancelable(false).show();
                });
            }
        }, "DinoPrepare").start();
    }

    private AlertDialog.Builder dialog(String title) {
        return new AlertDialog.Builder(this, android.R.style.Theme_Material_Dialog_Alert).setTitle(title);
    }

    private void chooseSize() {
        dialog("选择房间人数").setItems(new String[]{"双人房间　等一位好友", "三人房间　等两位好友"},
                (d, i) -> play(i + 2, "")).setNegativeButton("取消", null).show();
    }

    private void enterCode() {
        EditText code = new EditText(this);
        code.setHint("输入六位房间码");
        code.setGravity(Gravity.CENTER);
        code.setSingleLine(true);
        code.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS |
                InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        code.setImeOptions(EditorInfo.IME_ACTION_DONE);
        AlertDialog prompt = dialog("加入房间").setMessage("请与房主选择相同的角色阵容。")
                .setView(code).setPositiveButton("加入", null).setNegativeButton("取消", null).show();
        code.setTextColor(WHITE);
        code.setHintTextColor(0xffafbac8);
        prompt.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            String value = DinoBundle.roomCode(code.getText().toString());
            if (value.isEmpty()) {
                code.setError("请输入正确的六位字母或数字");
                return;
            }
            prompt.dismiss();
            play(0, value);
        });
        code.setOnEditorActionListener((v, action, event) -> {
            if (action != EditorInfo.IME_ACTION_DONE) return false;
            prompt.getButton(AlertDialog.BUTTON_POSITIVE).performClick();
            return true;
        });
        code.requestFocus();
        prompt.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE);
    }

    private void play(int people, String code) {
        if (running || rom == null) return;
        running = true;
        enabled(false);
        status.setText("正在启动…");
        int slot = prefs.getInt("slot", 0);
        prefs.edit().putInt("slot", (slot + 1) % SLOTS.length).apply();
        Intent intent = new Intent(this, SLOTS[slot]);
        intent.putExtra(GameActivity.EXTRA_LIBRARY, "dino");
        intent.putExtra(GameActivity.EXTRA_FOLDER, game.getPath());
        intent.putExtra(GameActivity.EXTRA_LOG, new File(game, "logs/game.log").getPath());
        intent.putExtra(GameActivity.EXTRA_ARGUMENTS, DinoBundle.arguments(rom, game, roster, people, code));
        intent.putExtra("dino.zh", true);
        startActivityForResult(intent, PLAY);
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == PLAY) {
            running = false;
            enabled(rom != null);
            if (result != RESULT_FIRST_USER) status.setText("游戏已结束，可重新开始");
        }
    }

    // A small, original skyline drawn in logical pixels, with a sunset over the road.
    private final class Skyline extends View {
        final Paint brush = new Paint();
        Skyline() { super(DinoHome.this); }
        void block(Canvas c, int color, float x, float y, float w, float h) {
            brush.setColor(color);
            c.drawRect(x, y, x+w, y+h, brush);
        }
        @Override protected void onDraw(Canvas c) {
            c.save();
            c.scale(getWidth()/360f, getHeight()/202f);
            brush.setShader(new LinearGradient(0, 0, 0, 164,
                    new int[]{0xff10182f,0xff243358,0xffb45254}, new float[]{0,.65f,1}, Shader.TileMode.CLAMP));
            c.drawRect(0,0,360,202,brush);
            brush.setShader(null);
            for(int i=0;i<50;i++) block(c,0x88fff0b0,(i*71)%359,(i*i*13)%100,1,1);
            for(int y=-35;y<=35;y++) {
                int x=(int)Math.sqrt(35*35-y*y);
                if (y<0 || y%5<3) block(c,0xfffa9651,168-x,128+y,2*x,1);
            }
            for(int i=0;i<48;i++) {
                int h=12+(i*37%29);
                block(c,0xff232443,i*8,166-h,8,h);
                for(int j=0;j<h-6;j+=5) if((i+j)%3==0) block(c,0xffcd7254,i*8+2,169-h+j,3,1);
            }
            block(c,INK,0,162,360,40);
            for(int i=0;i<6;i++) block(c,0xff2c3950,0,163+i*i,360,1);
            for(int i=-8;i<=8;i++) {
                brush.setColor(0xff2c3950); c.drawLine(170+i*7,162,170+i*36,202,brush);
            }
            block(c,0x48101a30,0,0,360,202);
            c.restore();
        }
    }
}
