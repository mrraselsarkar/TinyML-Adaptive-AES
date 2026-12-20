# Safety-Constrained TinyML-Based Adaptive AES for Energy-Aware IoT Systems

Code for the paper *Safety-Constrained TinyML-Based Adaptive AES for Energy-Aware IoT Systems* by
Shuvro Bhattacharjee, Mosammat Zannatul Ferduss, Md. Khabir Uddin Ahamed, Md. Ashiqussalehin and
Md Rasel Sarkar. Submitted to an Elsevier journal.

An int8 TensorFlow Lite policy on an ESP32 proposes 7, 8, 9 or 10 rounds of AES-128 for each message.
A deterministic mask outside the network removes every round below the minimum set by the message
sensitivity class and the communication risk, so the safety rule holds whatever the network outputs.
The AES keys of the 16 combinations of round count and sensitivity class are derived with HMAC-SHA256
and cached at startup.

## Contents

| Path | Content |
|---|---|
| `firmware/udp_sender/` | ESP-IDF project of the sender: battery reading through an INA219, the int8 policy (`model_data.h`, 5,280 bytes) run with TFLite Micro, the safety mask (`rl_mask.c`), reduced-round AES-128 with the FIPS-197 check, cached HMAC-SHA256 context keys, UDP transmission with acknowledgement and a CSV log over the serial port |
| `firmware/udp_receiver/` | ESP-IDF project of the receiver: decryption with the same cached keys, acknowledgement and a CSV log |
| `figures/make_training_plot.py` | Figure 3, training convergence of the Masked PPO policy, from the training log |
| `figures/make_plots.py` | Figure 4, rounds selected by the deployed policy, and Figure 6, multiblock savings |
| `analysis/multiblock_analysis.py` | Message period and pacing model, Welch tests with Holm correction, timing and energy fits, crossovers, consistency checks of the policy table |
| `analysis/energy_decomposition.py` | Split of the energy saving into a period part and a delta-power part, fit residuals, key-derivation profile |

## Firmware

Requirements:

- ESP-IDF 6.1 and two ESP32 boards; the `sdkconfig` files keep the build configuration of the
  experiments (ESP32 at 160 MHz).
- An INA219 on the sender (SDA on GPIO 21, SCL on GPIO 22, I2C address 0x40).
- The sender fetches `espressif/esp-tflite-micro` through the ESP-IDF component manager
  (`main/idf_component.yml`, `dependencies.lock`).

Before building, set the Wi-Fi network in both `main/main.c` files (`WIFI_SSID`, `WIFI_PASSWORD`) and
the receiver address in the sender (`RECEIVER_IP`). The receiver prints its address at startup.

```bash
cd firmware/udp_receiver
idf.py build
idf.py -p <PORT> flash monitor

cd ../udp_sender
idf.py build
idf.py -p <PORT> flash monitor
```

The sender reads commands from the serial port in the form `SEND|<type>|<message>`, with message
types 0 (routine telemetry), 1 (status report), 2 (private data) and 3 (critical command), and
messages of up to 256 bytes. Each message runs the policy and the mask once, encrypts every 16-byte
block with the selected round count and prints one CSV row with the selected round, the minimum
round, the encryption time and the UDP round trip.

## Figure and analysis scripts

Python 3.10 or later:

```bash
pip install -r requirements.txt

python figures/make_training_plot.py <main_step_logs.csv> <output-folder>
python figures/make_plots.py <supplementary-folder> <output-folder>
python analysis/multiblock_analysis.py <supplementary-folder> > multiblock_analysis_output.txt
python analysis/energy_decomposition.py <supplementary-folder> > energy_decomposition_output.txt
```

`<supplementary-folder>` is the folder with the CSV files of Supplementary Tables S1 to S4 of the
article.

## Data and code outside this repository

- The ESP32 timing and energy measurements are published with the article as Supplementary Tables
  S1 to S4.
- The PPO training code, the training log behind Figure 3 and the benchmark builds that produced
  Supplementary Tables S1 to S4 are available from the corresponding author on reasonable request.

## Security note

This is a research prototype. AES with 7 to 9 rounds is nonstandard and weaker than AES-128, the
prototype has no message authentication, and `aes_context_key.c` holds a demonstration master key in
the source. A real device needs a key provisioned into secure storage and authenticated encryption.

## Citation

Citation metadata is in `CITATION.cff`.

```bibtex
@article{bhattacharjee2026adaptiveaes,
  title  = {Safety-Constrained {TinyML}-Based Adaptive {AES} for Energy-Aware {IoT} Systems},
  author = {Bhattacharjee, Shuvro and Ferduss, Mosammat Zannatul and Ahamed, Md. Khabir Uddin and
            Ashiqussalehin, Md. and Sarkar, Md Rasel},
  note   = {Submitted},
  year   = {2026}
}
```

## License

MIT, see `LICENSE`.
