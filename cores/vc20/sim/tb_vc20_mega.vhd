-- T350 S1-S3, S10-S12: the cartridges in the machine. gen_megatest.py's program walks a script (register writes, reads with the value of VICE's source, RAM, battery memory,
-- flash commands, the reset key, a power cycle of the cartridge) against an image whose bytes name their address (img_byte), served by a model of the host's DDR2 port c_*:
-- reads with a latency from 50 ns to 870 ns (mig_arb: cart line max 706 ns with the worst video load), writes (cmd 000, c_wdf_wren, mask bit 1 = byte not written) taken
-- at random, c_rdy low in stretches, one read at a time. The memory is the cartridge's window (flash, RAM) with garbage in the RAM at the start and in all the rest.
-- The bench fails on any mismatch, on an access outside the window, on a hold that does not end (vc20_cart watches it), on a run that does not end, and at the end on any byte of the
-- DDR2 that differs from the model's (gen_megatest.py's runs). Ops (step 9) are what only the bench can do: the dirty map's test and clear, also while the machine
-- writes (a watch), the busy flag.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use work.vc20_megatest_pkg.all;

entity tb_vc20_mega is
end entity;

architecture sim of tb_vc20_mega is
  signal sys_clk, cpu_clk, mclk, ui_clk : std_logic := '0';
  signal sys_rst   : std_logic := '1';
  signal ui_rst    : std_logic := '1';
  signal reset_req : std_logic := '1';
  signal b_req, b_we, b_rom : std_logic := '0';
  signal b_addr  : std_logic_vector(15 downto 0) := (others => '0');
  signal b_wdata : std_logic_vector(7 downto 0) := (others => '0');
  signal port_req, port_rom, port_we : std_logic;
  signal port_addr  : std_logic_vector(15 downto 0);
  signal port_wdata : std_logic_vector(7 downto 0);
  signal win_use, win_rom, win_we : std_logic;
  signal win_addr  : std_logic_vector(15 downto 0);
  signal win_wdata : std_logic_vector(7 downto 0);
  signal dma_req_tgl : std_logic := '0';
  signal dma_done_tgl : std_logic;
  signal dma_addr  : std_logic_vector(15 downto 0) := (others => '0');
  signal dma_rdata : std_logic_vector(7 downto 0);
  signal cw_we, cw_re : std_logic := '0';
  signal cw_addr : std_logic_vector(16 downto 0) := (others => '0');
  signal cw_wdata : std_logic_vector(7 downto 0) := (others => '0');
  signal cw_rdata : std_logic_vector(7 downto 0);
  signal done : boolean := false;
  signal c_addr   : std_logic_vector(26 downto 0);
  signal c_cmd    : std_logic_vector(2 downto 0);
  signal c_en     : std_logic;
  signal c_rdy    : std_logic;
  signal ok_s     : std_logic := '1';
  signal c_rd_data : std_logic_vector(127 downto 0) := (others => '0');
  signal c_rd_valid : std_logic := '0';
  signal c_wdf_data : std_logic_vector(127 downto 0);
  signal c_wdf_mask : std_logic_vector(15 downto 0);
  signal c_wdf_wren : std_logic;
  signal ddr_errors : integer := 0;
  signal ddr_lines  : integer := 0;
  signal ddr_writes : integer := 0;
  signal ddr_acc    : integer := 0;
  signal ddr_maxlat : integer := 0;
  signal chk_req, chk_done : std_logic := '0';
  signal chk_bad    : integer := 0;
  signal ram_req, ram_done : std_logic := '0';
  signal ram_bad    : integer := 0;
begin
  sys_clk <= not sys_clk after 15.859 ns when not done;
  cpu_clk <= not cpu_clk after 5 ns when not done;
  ui_clk  <= not ui_clk after 6.667 ns when not done;
  mclk    <= not mclk after 40.69 ns when not done;
  ui_rst  <= '0' after 200 ns;
  port_req   <= b_req or win_use;
  port_addr  <= b_addr  when b_req = '1' else win_addr;
  port_rom   <= b_rom   when b_req = '1' else win_rom;
  port_we    <= b_we    when b_req = '1' else win_we;
  port_wdata <= b_wdata when b_req = '1' else win_wdata;

  dut : entity work.vc20_core
    generic map (SPEEDUP => BENCH_SPEEDUP)
    port map (
      sys_clk => sys_clk, sys_rst => sys_rst, cpu_clk => cpu_clk, mclk => mclk,
      reset_req => reset_req, halt_req => '0', halted => open,
      keys => (others => '0'), joy1 => "00000", joy2 => "00000", restore => '0',
      iec_atn_i => '1', iec_clk_i => '1', iec_data_i => '1',
      iec_atn_o => open, iec_clk_o => open, iec_data_o => open,
      dma_req_tgl => dma_req_tgl, dma_addr => dma_addr, dma_we => '0', dma_wdata => x"00",
      dma_rom => '0', dma_done_tgl => dma_done_tgl, dma_rdata => dma_rdata, dbg_busy => b_req,
      win_port_use => win_use, win_port_addr => win_addr, win_port_rom => win_rom,
      win_port_we => win_we, win_port_wdata => win_wdata,
      port_req => port_req, port_addr => port_addr, port_rom => port_rom, port_we => port_we,
      port_wdata => port_wdata, ram_rdata => open,
      pix_color => open, pix_x => open, pix_y => open, audio_l => open, audio_r => open,
      cw_we => cw_we, cw_re => cw_re, cw_addr => cw_addr, cw_wdata => cw_wdata, cw_rdata => cw_rdata,
      cw_ack => open, cw_irq => open, px_we => open, px_re => open, px_rdata => x"00",
      px_ev_vsync => '0', px_ev_flip => '0', build => x"00000000", ddr_cal => (others => '0'),
      ui_clk => ui_clk, ui_rst => ui_rst,
      c_addr => c_addr, c_cmd => c_cmd, c_en => c_en, c_rdy => c_rdy, c_rd_data => c_rd_data, c_rd_valid => c_rd_valid,
      c_wdf_data => c_wdf_data, c_wdf_mask => c_wdf_mask, c_wdf_wren => c_wdf_wren);

  -- the host's DDR2 port as a model (mig_arb's c_*: command and data at once, c_rdy only while c_en, one read at a time, strict order): the memory is the
  -- cartridge's window at 0x01000000 and all that follows it up to ALLOC, flash from img_byte and the rest garbage; a write takes the bytes whose mask bit is 0
  c_rdy <= c_en and ok_s;
  ddr : process (ui_clk)
    type mem_t is array (natural range <>) of integer range 0 to 255;
    type mem_p is access mem_t;
    variable mem, ref : mem_p;
    variable inited : boolean := false;
    variable lf : unsigned(31 downto 0) := x"1234ABCD";
    variable stall : integer := 0;
    variable rd_busy : boolean := false;
    variable cnt, waited, base, rel, v, bad : integer := 0;
    variable line : std_logic_vector(127 downto 0);
    variable seen_chk, seen_ram : std_logic := '0';
    variable inwin : boolean;
  begin
    if rising_edge(ui_clk) then
      if not inited then
        mem := new mem_t(0 to ALLOC - 1); ref := new mem_t(0 to ALLOC - 1);
        for o in 0 to ALLOC - 1 loop
          if o < FLASH_SIZE then v := to_integer(unsigned(img_byte(o))); else v := garb(o); end if;
          mem(o) := v; ref(o) := v;
        end loop;
        for r in 0 to N_RUNS - 1 loop
          if N_RUNS > 0 then
            for o in RUN_LO(r) to RUN_LO(r) + RUN_LEN(r) - 1 loop ref(o) := RUN_VAL(r); end loop;
          end if;
        end loop;
        inited := true;
      end if;
      c_rd_valid <= '0';
      -- the command that is taken at this edge
      if c_en = '1' and c_rdy = '1' then
        base := to_integer(unsigned(c_addr)) * 2;
        rel := base - 16#01000000#;
        inwin := (rel >= 0 and rel + 16 <= FLASH_SIZE) or (rel >= RAM_BASE and rel + 16 <= RAM_BASE + RAM_SIZE);
        ddr_acc <= ddr_acc + 1;
        if (c_cmd /= "001" and c_cmd /= "000") or not inwin or (rel mod 16) /= 0 or (c_cmd = "000" and c_wdf_wren = '0') or (c_cmd = "001" and c_wdf_wren = '1') then
          report "FAIL DDR2: access " & integer'image(base) & " cmd " & integer'image(to_integer(unsigned(c_cmd))) & " wren " & std_logic'image(c_wdf_wren) &
                 " outside the window or malformed" severity error;
          ddr_errors <= ddr_errors + 1;
        elsif c_cmd = "000" then
          for k in 0 to 15 loop
            if c_wdf_mask(k) = '0' then mem(rel + k) := to_integer(unsigned(c_wdf_data(8 * k + 7 downto 8 * k))); end if;
          end loop;
          ddr_writes <= ddr_writes + 1;
        else
          if rd_busy then
            report "FAIL DDR2: a read taken while another is open" severity error;
            ddr_errors <= ddr_errors + 1;
          end if;
          for k in 0 to 15 loop line(8 * k + 7 downto 8 * k) := std_logic_vector(to_unsigned(mem(rel + k), 8)); end loop;
          rd_busy := true; waited := 0;
          lf := lf(30 downto 0) & (lf(31) xor lf(21) xor lf(1) xor lf(0));
          case to_integer(lf(3 downto 0)) is
            when 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 => cnt := 8 + to_integer(lf(8 downto 4)) / 2;        -- 55 ... 160 ns
            when 10 | 11 | 12 | 13 | 14 => cnt := 40 + to_integer(lf(9 downto 4));                           -- 270 ... 700 ns
            when others => cnt := 100 + to_integer(lf(9 downto 4)) / 2;                                       -- 670 ... 870 ns
          end case;
        end if;
      elsif rd_busy then
        waited := waited + 1;
        if waited >= cnt then
          c_rd_data <= line; c_rd_valid <= '1'; rd_busy := false;
          ddr_lines <= ddr_lines + 1;
          if waited * 7 > ddr_maxlat then ddr_maxlat <= waited * 7; end if;
        end if;
      end if;
      -- the next clock's permission: mostly on, stretches off
      lf := lf(30 downto 0) & (lf(31) xor lf(21) xor lf(1) xor lf(0));
      if stall > 0 then
        stall := stall - 1; ok_s <= '0';
      elsif lf(7 downto 0) < 8 then
        stall := to_integer(lf(12 downto 8)); ok_s <= '0';
      else
        ok_s <= lf(2) or lf(5) or lf(9);
      end if;
      -- the RAM of the cartridge is all zero (the clear of a power cycle is done)
      if ram_req /= seen_ram then
        seen_ram := ram_req; bad := 0;
        for o in RAM_BASE to RAM_BASE + RAM_SIZE - 1 loop
          if mem(o) /= 0 then bad := bad + 1; end if;
        end loop;
        ram_bad <= bad; ram_done <= ram_req;
      end if;
      -- the check of the whole content against the model's runs
      if chk_req /= seen_chk then
        seen_chk := chk_req; bad := 0;
        for o in 0 to ALLOC - 1 loop
          if mem(o) /= ref(o) then
            if bad < 8 then
              report "FAIL DDR2 content at " & integer'image(o) & " (0x" & to_hstring(to_unsigned(o, 24)) & "): " & integer'image(mem(o)) & " expected " & integer'image(ref(o)) severity error;
            end if;
            bad := bad + 1;
          end if;
        end loop;
        chk_bad <= bad; chk_done <= chk_req;
      end if;
    end if;
  end process;

  stim : process
    variable fails : integer := 0;
    variable v, w : std_logic_vector(7 downto 0);
    variable t : integer;
    procedure pwrite (rom : std_logic; a : integer; d : std_logic_vector(7 downto 0)) is
    begin
      wait until rising_edge(sys_clk);
      b_req <= '1'; b_we <= '1'; b_rom <= rom;
      b_addr <= std_logic_vector(to_unsigned(a, 16)); b_wdata <= d;
      wait until rising_edge(sys_clk);
      b_req <= '0'; b_we <= '0';
    end procedure;
    procedure cwwrite (a : integer; d : integer) is
    begin
      wait until rising_edge(cpu_clk);
      cw_addr <= std_logic_vector(to_unsigned(a, 17)); cw_wdata <= std_logic_vector(to_unsigned(d, 8)); cw_we <= '1';
      wait until rising_edge(cpu_clk); cw_we <= '0';
    end procedure;
    procedure cwread (a : integer; r : out integer) is
    begin
      wait until rising_edge(cpu_clk);
      cw_addr <= std_logic_vector(to_unsigned(a, 17)); cw_re <= '1';
      wait until rising_edge(cpu_clk); cw_re <= '0';
      wait until rising_edge(cpu_clk); wait until rising_edge(cpu_clk); wait until rising_edge(cpu_clk);
      r := to_integer(unsigned(cw_rdata));
    end procedure;
    procedure dmaread (a : integer; r : out std_logic_vector(7 downto 0)) is
      variable tg : std_logic;
    begin
      tg := dma_done_tgl;
      wait until rising_edge(sys_clk);
      dma_addr <= std_logic_vector(to_unsigned(a, 16));
      dma_req_tgl <= not dma_req_tgl;
      wait until rising_edge(sys_clk) and dma_done_tgl /= tg;
      r := dma_rdata;
    end procedure;
    procedure clear_range (lo, hi : integer) is
    begin
      for a in lo to hi loop pwrite('0', a, x"00"); end loop;
    end procedure;
    -- the dirty map: test the piece and clear it (CART_DIRTY_IDX, CART_DIRTY_CMD b0), wait for the answer, b0 = the piece was marked
    procedure dtest (p : integer; r : out boolean) is
      variable q, n : integer := 0;
    begin
      cwwrite(16#0D8#, p mod 256); cwwrite(16#0D9#, p / 256); cwwrite(16#0DA#, 1);
      loop
        cwread(16#0DA#, q);
        exit when (q / 4) mod 2 = 0 or n > 300;
        n := n + 1;
      end loop;
      if n > 300 then
        report "FAIL: the dirty map does not answer" severity error; fails := fails + 1;
      end if;
      r := (q mod 2) = 1;
    end procedure;
    -- a flash cartridge that is put in or power cycled: the busy flag (b3) is set while its RAM is cleared and does not come back after it has dropped, and when it drops the RAM is zero
    procedure clear_check is
      variable q, n : integer := 0;
    begin
      if CART_TYPE >= 3 and CART_TYPE <= 5 then
        cwread(16#0DA#, q);
        if (q / 8) mod 2 = 0 then report "FAIL: the busy flag is clear right after a power cycle (the RAM clear runs)" severity error; fails := fails + 1; end if;
        loop
          cwread(16#0DA#, q);
          exit when (q / 8) mod 2 = 0 or n > 40000;
          n := n + 1; wait for 5 us;
        end loop;
        if n > 40000 then report "FAIL: the busy flag stays set after a power cycle" severity error; fails := fails + 1; end if;
        ram_req <= not ram_req; wait until ram_done = ram_req;
        if ram_bad /= 0 then report "FAIL: " & integer'image(ram_bad) & " bytes of the cartridge RAM are not zero when the busy flag drops after a power cycle" severity error; fails := fails + 1; end if;
        wait for 20 us;
        cwread(16#0DA#, q);
        if (q / 8) mod 2 /= 0 then report "FAIL: the busy flag is set again after the RAM clear" severity error; fails := fails + 1; end if;
        ram_req <= not ram_req; wait until ram_done = ram_req;
        if ram_bad /= 0 then report "FAIL: the cartridge RAM changed after the busy flag dropped (" & integer'image(ram_bad) & " bytes)" severity error; fails := fails + 1; end if;
      end if;
    end procedure;
    variable seen : boolean_vector(0 to 2047) := (others => false);
    variable watching : boolean := false;
    variable w_lo, w_cnt : integer := 0;
    variable mark_acc : integer := 0;
    variable lo, hi : integer;
    variable miss, hold : integer;
    variable q : integer;
    procedure sweep is
      variable r : boolean;
    begin
      for i in 0 to w_cnt - 1 loop
        dtest(w_lo + i, r);
        if r then seen(w_lo + i) := true; end if;
      end loop;
    end procedure;
    procedure do_op (k : integer) is
      variable r : boolean;
      variable n : integer;
    begin
      case OP_KIND(k) is
        when 1 =>                         -- dirty map: pieces A .. A + B - 1 tested and cleared, DSTR from C has what they must say
          for i in 0 to OP_B(k) - 1 loop
            dtest(OP_A(k) + i, r);
            if r /= (DSTR(OP_C(k) + i + 1) = '1') then
              report "FAIL dirty map: piece " & integer'image(OP_A(k) + i) & " says " & boolean'image(r) & " (op " & integer'image(k) & ")" severity error;
              fails := fails + 1;
            end if;
          end loop;
        when 2 =>                         -- the "any" flag is A, and B = 1 clears it (and it must read 0 then)
          cwread(16#0DA#, q);
          if ((q / 2) mod 2) /= OP_A(k) then
            report "FAIL dirty map: the any flag reads " & integer'image((q / 2) mod 2) & " (op " & integer'image(k) & ")" severity error; fails := fails + 1;
          end if;
          if OP_B(k) = 1 then
            cwwrite(16#0DA#, 2);
            wait for 1 us;
            cwread(16#0DA#, q);
            if ((q / 2) mod 2) /= 0 then
              report "FAIL dirty map: the any flag does not clear (op " & integer'image(k) & ")" severity error; fails := fails + 1;
            end if;
          end if;
        when 3 =>                         -- watch pieces A .. A + B - 1 while the machine goes on: every test also clears
          w_lo := OP_A(k); w_cnt := OP_B(k); seen := (others => false); watching := true;
        when 4 =>                         -- end of the watch: the flash is quiet, two more sweeps, what was seen must be what DSTR from C says
          sweep; sweep; watching := false;
          for i in 0 to w_cnt - 1 loop
            if seen(w_lo + i) /= (DSTR(OP_C(k) + i + 1) = '1') then
              report "FAIL dirty watch: piece " & integer'image(w_lo + i) & " seen " & boolean'image(seen(w_lo + i)) & " (op " & integer'image(k) & ")" severity error;
              fails := fails + 1;
            end if;
          end loop;
        when 5 =>                         -- the flash busy flag is A
          cwread(16#0DA#, q);
          if ((q / 8) mod 2) /= OP_A(k) then
            report "FAIL: the busy flag reads " & integer'image((q / 8) mod 2) & " (op " & integer'image(k) & ")" severity error; fails := fails + 1;
          end if;
        when 6 =>                         -- wait for the flash to be idle
          n := 0;
          loop
            cwread(16#0DA#, q);
            exit when (q / 8) mod 2 = 0 or n > 20000;
            n := n + 1; wait for 5 us;
          end loop;
          if n > 20000 then report "FAIL: the flash stays busy" severity error; fails := fails + 1; end if;
        when 7 => mark_acc := ddr_acc;    -- the DDR2 access count now
        when 8 =>                         -- ... and nothing since (A = 0), or something (A = 1)
          if (ddr_acc /= mark_acc) /= (OP_A(k) = 1) then
            report "FAIL: " & integer'image(ddr_acc - mark_acc) & " DDR2 accesses since the mark (op " & integer'image(k) & ")" severity error; fails := fails + 1;
          end if;
        when others => report "FAIL: op " & integer'image(k) & " is not known" severity error; fails := fails + 1;
      end case;
    end procedure;
  begin
    wait for 200 ns;
    sys_rst <= '0';
    for i in 0 to 8191 loop pwrite('1', 16#2000# + i, MEGA_KERNAL(i)); end loop;
    cwwrite(16#0A1#, RAM_EXT);          -- the memory expansion as the app writes it
    cwwrite(16#0D1#, CART_TYPE);        -- type: 1 Mega-Cart, 0 a plain image
    cwwrite(16#0D2#, CART_MAP);
    cwwrite(16#0D0#, 3);                -- present, power cycle (the app leaves the bit set for microseconds, the bench for a few sys_clk)
    wait for 1 us;
    cwwrite(16#0D0#, 1);
    wait for 2 us;
    clear_check;
    reset_req <= '0';
    for poll in 0 to 400000 loop
      if watching then sweep; else wait for 50 us; end if;
      dmaread(16#02FC#, v);
      if v = x"01" then                 -- the reset key
        reset_req <= '1'; wait for 2 us; reset_req <= '0'; wait for 600 us;
        q := 0; dmaread(16#02FC#, v);
        while v /= x"00" and q < 4000 loop wait for 50 us; dmaread(16#02FC#, v); q := q + 1; end loop;     -- the program has started again
      elsif v = x"03" then              -- the cartridge out and in, the RAM windows cleared by the app
        reset_req <= '1';
        cwwrite(16#0D0#, 0); cwwrite(16#0D0#, 3); wait for 1 us; cwwrite(16#0D0#, 1);
        if RAM_SIZE = 0 then
          clear_range(16#2000#, 16#7FFF#); clear_range(16#A000#, 16#BFFF#); clear_range(16#0400#, 16#0FFF#); clear_range(16#9800#, 16#9FFF#);
        end if;
        wait for 2 us; clear_check; reset_req <= '0'; wait for 600 us;
        q := 0; dmaread(16#02FC#, v);
        while v /= x"00" and q < 4000 loop wait for 50 us; dmaread(16#02FC#, v); q := q + 1; end loop;     -- the RAM is cleared (the machine is held for it) and the program has started again
      elsif v = x"02" then
        exit;
      elsif unsigned(v) >= 16 then      -- an op: done, then the program is let go
        do_op(to_integer(unsigned(v)) - 16);
        pwrite('0', 16#02FC#, x"00");
      end if;
    end loop;
    dmaread(16#02FC#, v);
    if v /= x"02" then report "FAIL: the program did not end" severity error; fails := fails + 1; end if;
    dmaread(16#02F4#, v); dmaread(16#02F5#, w);
    t := to_integer(unsigned(w)) * 256 + to_integer(unsigned(v));
    if t /= MEGA_READS then
      report "FAIL: " & integer'image(t) & " reads done, " & integer'image(MEGA_READS) & " expected" severity error; fails := fails + 1;
    end if;
    dmaread(16#02F8#, v);
    if v /= x"00" then
      report "FAIL: " & integer'image(to_integer(unsigned(v))) & " reads differ from the model" severity error; fails := fails + 1;
      dmaread(16#02F0#, v); dmaread(16#02F1#, w);
      report "first: got " & integer'image(to_integer(unsigned(v))) & " expected " & integer'image(to_integer(unsigned(w))) severity error;
      dmaread(16#02F2#, v); dmaread(16#02F3#, w);
      report "first at " & integer'image(to_integer(unsigned(w)) * 256 + to_integer(unsigned(v))) severity error;
    end if;
    if CART_TYPE >= 3 and CART_TYPE <= 5 then                    -- the flash cartridges: idle, then the whole DDR2 against the model
      wait for 300 us;
      q := 0;
      loop
        cwread(16#0DA#, w_cnt);
        exit when (w_cnt / 8) mod 2 = 0 or q > 40000;
        q := q + 1; wait for 5 us;
      end loop;
      if q > 40000 then report "FAIL: the flash stays busy at the end" severity error; fails := fails + 1; end if;
      wait for 50 us;
      chk_req <= not chk_req;
      wait until chk_done = chk_req;
      if chk_bad /= 0 then
        report "FAIL: " & integer'image(chk_bad) & " bytes of the DDR2 differ from the model" severity error; fails := fails + 1;
      end if;
    end if;
    if ddr_errors /= 0 then fails := fails + 1; end if;
    if RAM_SIZE = 0 and ddr_writes /= 0 then report "FAIL: a read only image was written to" severity error; fails := fails + 1; end if;
    cwread(16#0D4#, lo); cwread(16#0D5#, hi); miss := hi * 256 + lo;
    cwread(16#0D6#, lo); cwread(16#0D7#, hi); hold := hi * 256 + lo;
    report "ok   " & integer'image(MEGA_READS) & " reads, " & integer'image(ddr_lines) & " lines fetched (" & integer'image(miss) & " counted), " & integer'image(ddr_writes) &
           " DDR2 writes, held " & integer'image(hold * 256) & " clocks, DDR2 model latency up to " & integer'image(ddr_maxlat) & " ns";
    if fails = 0 then report "PASS tb_vc20_mega"; else report "FAILED tb_vc20_mega: " & integer'image(fails) severity error; end if;
    done <= true;
    wait;
  end process;
end architecture;
