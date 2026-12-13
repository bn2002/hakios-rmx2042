package com.hakios.bootios;

import android.app.Activity;
import android.os.Bundle;
import android.view.View;
import android.widget.Button;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.InputStreamReader;

public class MainActivity extends Activity {

    /* The loader looks for this in ramoops' pmsg zone; it survives the reboot and is consumed once. */
    private static final String FLAG = "DARWIN-REDWOOD:BOOT-XNU";

    private TextView status;
    private Button boot;
    private Button check;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.main);
        status = (TextView) findViewById(R.id.status);
        boot = (Button) findViewById(R.id.boot);
        check = (Button) findViewById(R.id.check);

        boot.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                bootIntoIos();
            }
        });
        check.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                checkRoot();
            }
        });
    }

    private void say(final String text) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                status.setText(text);
            }
        });
    }

    private void enable(final boolean on) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                boot.setEnabled(on);
                check.setEnabled(on);
            }
        });
    }

    private static class Result {
        int code;
        String out;
    }

    private static Result su(String command) {
        Result r = new Result();
        StringBuilder sb = new StringBuilder();
        Process p = null;
        try {
            p = Runtime.getRuntime().exec(new String[] { "su", "-c", command });
            BufferedReader reader = new BufferedReader(new InputStreamReader(p.getInputStream()));
            String line;
            while ((line = reader.readLine()) != null) {
                sb.append(line).append('\n');
            }
            BufferedReader err = new BufferedReader(new InputStreamReader(p.getErrorStream()));
            while ((line = err.readLine()) != null) {
                sb.append(line).append('\n');
            }
            r.code = p.waitFor();
        } catch (Exception e) {
            r.code = -1;
            sb.append(e.toString());
        } finally {
            if (p != null) {
                p.destroy();
            }
        }
        r.out = sb.toString().trim();
        return r;
    }

    private void checkRoot() {
        enable(false);
        say("Asking for root…");
        new Thread(new Runnable() {
            @Override
            public void run() {
                Result r = su("id");
                if (r.code == 0 && r.out.contains("uid=0")) {
                    say("Root OK. Tap BOOT iOS to boot into iOS.");
                } else {
                    say("No root. Open Magisk, allow \"Boot iOS\" in the Superuser tab, then try again.\n" + r.out);
                }
                enable(true);
            }
        }).start();
    }

    private void bootIntoIos() {
        enable(false);
        say("Setting the boot flag…");
        new Thread(new Runnable() {
            @Override
            public void run() {
                Result r = su("printf " + FLAG + " > /dev/pmsg0");
                if (r.code != 0) {
                    say("Could not set the flag (Magisk root is required).\n" + r.out);
                    enable(true);
                    return;
                }
                say("Flag set. Rebooting into iOS…");
                try {
                    Thread.sleep(600);
                } catch (InterruptedException ignored) {
                }
                su("reboot");
            }
        }).start();
    }
}
